#include "QmCardCatalogInternal.h"

#include <base/lock.h>
#include <base/log.h>
#include <base/math.h>
#include <base/perf_timer.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/engine.h>
#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/shared/localization.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsPersonalization.h>
#include <game/client/QmUi/SettingsPreview.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/binds.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/bind_index.h>
#include <game/client/components/qmclient/hook_countdown.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/qm_music_hook_registry.h>
#include <game/client/components/qmclient/qmclient_utils.h>
#include <game/client/components/qmclient/translate/translate_backend.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui_listbox.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

using namespace FontIcons;

void CMenus::RenderQmHudDummyMiniViewContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool Expanded, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	// 行距由行自己声明（声明阶段记到上一行末尾），行后不再补 Space。
	const auto DeclaredCheckbox = [&](CUIRect &, float Height, float Spacing, const void *pId, const char *pTextId, const char *pText, int *pValue) {
		CUIRect Row;
		return Flow.Control(pTextId, Height, Row, Spacing) && RenderQmHudCheckbox(Row, Height, 0.0f, pId, pTextId, pText, pValue);
	};
	DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmDummyMiniView, "Enable dummy window", Localize("Enable dummy window"), &g_Config.m_QmDummyMiniView);
	const auto DummyViewRows = SettingsDependentRows::Reveal("dummy-view", this, Flow, g_Config.m_QmDummyMiniView);
	if(!DummyViewRows)
		return;
	// 「启用虚拟窗口」→「仅当另一个 Tee 不在屏幕时显示」是一个新分区：间距由这一行声明成分区档。
	// 旧写法先补 LineHeight*0.8 再让行补 1×，两份叠加，实际间距随行高漂移。
	DeclaredCheckbox(Content, LineHeight, ui_token::settings::SectionGap(LineSpacing), &g_Config.m_QmDummyMiniViewAuto, "Only show when the other Tee is not on screen", Localize("Only show when the other Tee is not on screen"), &g_Config.m_QmDummyMiniViewAuto);
	float SectionReveal = 0.0f;
	if(!qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, Content, "qm:dummy_miniview", CurrentSettingsContentMetrics(), &SectionReveal, PrewarmOnly || Ui()->RenderOnly()))
		return;
	const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);

	CUIRect Row, LabelColumn, ControlColumn;
	auto RenderValue = [&](const char *pTextId, const char *pText, const void *pInputId, int *pValue, int MinValue, int MaxValue) {
		if(Flow.Control(pTextId, CurrentSettingsContentMetrics().m_LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		{
			SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
			RenderQmHudLabel(pTextId, &LabelColumn, Localize(pText), BodySize);
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(pInputId, &Row, pValue, &LabelColumn);
			RenderQmSettingsSliderWithValueInput(pInputId, ControlColumn, pValue, MinValue, MaxValue, "%", PrewarmOnly);
		}
	};
	static int s_QmDummyMiniViewSizeInputId;
	static int s_QmDummyMiniViewZoomInputId;
	RenderValue("qmclient-dummy-window-size", "Dummy window size", &s_QmDummyMiniViewSizeInputId, &g_Config.m_QmDummyMiniViewSize, 50, 200);
	RenderValue("qmclient-dummy-window-zoom", "Dummy window zoom", &s_QmDummyMiniViewZoomInputId, &g_Config.m_QmDummyMiniViewZoom, 10, 300);
}

void CMenus::RenderQmHudDynamicIslandContent(CUIRect &Content, float LineHeight, float LineSpacing)
{
	CSettingsContentLayoutFlow Flow(Content);
	// 行距由行自己声明（声明阶段记到上一行末尾），行后不再补 Space。
	const auto DeclaredCheckbox = [&](CUIRect &, float Height, float Spacing, const void *pId, const char *pTextId, const char *pText, int *pValue) {
		CUIRect Row;
		return Flow.Control(pTextId, Height, Row, Spacing) && RenderQmHudCheckbox(Row, Height, 0.0f, pId, pTextId, pText, pValue);
	};

	// 灵动岛总开关：关闭后走原版 HUD 样式；下列灵动岛专属行只在该开关开启时存在。
	DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmHudIslandEnabled, "Enable Dynamic Island", Localize("Enable Dynamic Island"), &g_Config.m_QmHudIslandEnabled);
	if(const auto IslandRows = SettingsDependentRows::Reveal("island-enabled", this, Flow, g_Config.m_QmHudIslandEnabled))
	{
		DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmHudIslandShowTeam, "Show team", Localize("Show team"), &g_Config.m_QmHudIslandShowTeam);
		DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmFinishSummary, "Show finish summary", Localize("Show finish summary"), &g_Config.m_QmFinishSummary);
		// 存档/读档提醒与高光保存通知走同一套灵动岛消息位，但由各自开关独立控制，互不从属。
		DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmHudIslandSaveMessages, "Save and restore notifications", Localize("Save and restore notifications"), &g_Config.m_QmHudIslandSaveMessages);
		DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmHudIslandHighlights, "Highlight save notifications", Localize("Highlight save notifications"), &g_Config.m_QmHudIslandHighlights);
		char aLastLabel[256];
		str_format(aLastLabel, sizeof(aLastLabel), "%s · %s", Localize("Gores"), Localize("Notify me when I'm the last unfrozen player"));
		DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmNotifyWhenLast, "Notify me when I'm the last unfrozen player", aLastLabel, &g_Config.m_QmNotifyWhenLast);
		if(const auto LastRows = SettingsDependentRows::Reveal("island-last", this, Flow, g_Config.m_QmNotifyWhenLast))
		{
			CUIRect Row;
			if(Flow.Control("island-last-text", LineHeight, Row, ui_token::settings::SubRowGap(LineSpacing)))
			{
				static CLineInput s_LastInput(g_Config.m_QmNotifyWhenLastText, sizeof(g_Config.m_QmNotifyWhenLastText));
				s_LastInput.SetEmptyText(Localize("You're the last unfrozen player!"));
				IUiContext Context = SettingsUiContext("island_last_text");
				ui_widget::InputField(Context, &s_LastInput, Row, nullptr, CurrentSettingsContentMetrics().m_BodySize, nullptr, true);
			}
		}
#if defined(CONF_FAMILY_WINDOWS) && defined(_MSC_VER)
		auto &Qq = GameClient()->m_IslandMessages.Qq();
		if(DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmHudIslandQq, "Read QQ messages from Windows notifications", Localize("Read QQ messages from Windows notifications"), &g_Config.m_QmHudIslandQq) &&
			Flow.Input() && !Ui()->RenderOnly())
		{
			if(g_Config.m_QmHudIslandQq)
				Qq.RequestAccess();
			else
				Qq.Stop();
		}
		if(const auto QqRows = SettingsDependentRows::Reveal("island-qq", this, Flow, g_Config.m_QmHudIslandQq))
		{
			CUIRect Row;
			if(Flow.Control("island-qq-access", LineHeight, Row, ui_token::settings::SubRowGap(LineSpacing)))
			{
				using EAccess = QmIslandMessages::CQqNotifications::EAccess;
				const char *pStatus;
				switch(Qq.Access())
				{
				case EAccess::ALLOWED: pStatus = Localize("Only new QQ notifications appear in game"); break;
				case EAccess::DENIED: pStatus = Localize("Allow notification access in Windows settings"); break;
				case EAccess::UNAVAILABLE: pStatus = Localize("Windows notification access is unavailable"); break;
				default: pStatus = Localize("Waiting for notification access…"); break;
				}
				RenderQmHudLabel("island-qq-access", &Row, pStatus, CurrentSettingsContentMetrics().m_BodySize);
			}
		}
#endif
	}

	// 系统媒体控制是 HUD 级功能（灵动岛与原版 HUD 都用它），不随灵动岛开关隐藏。
	// 来源开关决定是否读取系统媒体会话（Windows SMTC / Linux MPRIS，含网易云、
	// Spotify、LX Music 等来源）；显示开关只控制 HUD 是否绘制歌曲信息。两者语义不同。
	DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmSmtcEnable, "Enable system media control", Localize("Enable system media control"), &g_Config.m_QmSmtcEnable);
	if(const auto SmtcRows = SettingsDependentRows::Reveal("smtc-enabled", this, Flow, g_Config.m_QmSmtcEnable))
	{
		DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmSmtcShowHud, "Show system media info on HUD", Localize("Show system media info on HUD"), &g_Config.m_QmSmtcShowHud);
		// 歌名/歌手常显只作用于灵动岛里的系统媒体信息，因此同时跟随灵动岛与 HUD 显示开关。
		if(const auto TrackDetailsRows = SettingsDependentRows::Reveal("system-media-hud-details", this, Flow, g_Config.m_QmHudIslandEnabled && g_Config.m_QmSmtcShowHud))
		{
			DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmHudIslandAlwaysShowTrackDetails, "Always show song title and artist", Localize("Always show song title and artist"), &g_Config.m_QmHudIslandAlwaysShowTrackDetails);
		}
	}

	// 灵动岛外观属于「Enable Dynamic Island」从属块；背景色收进卡片自己的「个性调整」。
	// 个性调整统一放在卡片最底部，不插在顶层并列开关之间。
	if(const auto IslandPersonalization = SettingsDependentRows::Reveal("island-personalization", this, Flow, g_Config.m_QmHudIslandEnabled))
	{
		static CButtonContainer s_DynamicIslandBgColorId;
		float SectionReveal = 0.0f;
		if(qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, Content, "qm:dynamic_island", CurrentSettingsContentMetrics(), &SectionReveal, Ui()->RenderOnly()))
		{
			const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);
			// 颜色弹窗里的 A(透明度) 是整块板的通透度（亚克力）：开高斯模糊时模糊照旧，
			// 板越透越看得见后面的画面；A=0 时整块板连外圈阴影一起消失。
			CUIRect ColorRow;
			if(Flow.Control("hud-QmHudIslandBgColor", CurrentSettingsContentMetrics().m_ButtonHeight, ColorRow, ui_token::settings::RowGap(LineSpacing)))
			{
				DoLine_AlphaColorPicker(&s_DynamicIslandBgColorId, CurrentSettingsContentMetrics(), &ColorRow, Localize("Background color"), &g_Config.m_QmHudIslandBgColor, &g_Config.m_QmHudIslandBgOpacity, CConfig::ms_QmHudIslandBgColor, CConfig::ms_QmHudIslandBgOpacity);
			}
			const auto &Metrics = CurrentSettingsContentMetrics();
			DeclaredCheckbox(Content, LineHeight, ui_token::settings::RowGap(LineSpacing), &g_Config.m_QmHudIslandLogo, "Show the QmClient logo when the left side of the Dynamic Island is empty", Localize("Show the QmClient logo when the left side of the Dynamic Island is empty"), &g_Config.m_QmHudIslandLogo);
			CUIRect GlowRow;
			if(Flow.Control("hud-QmHudIslandGlow", LineHeight, GlowRow, ui_token::settings::RowGap(LineSpacing)))
			{
				CUIRect Label, Control;
				SplitSettingsControlRow(GlowRow, Metrics, &Label, &Control);
				RenderQmHudLabel("hud-QmHudIslandGlow", &Label, Localize("Edge glow"), Metrics.m_BodySize);
				const char *apChoices[] = {Localize("Off"), Localize("On events"), Localize("Always")};
				static CButtonContainer s_aChoices[std::size(apChoices)];
				const int Current = g_Config.m_QmHudIslandGlow;
				const int Selected = DoSegmentedChoice(s_aChoices, apChoices, std::size(apChoices), Current, Control, ui_token::radius::BASE, nullptr, Metrics.m_BodySize, &g_Config.m_QmHudIslandGlow);
				if(Flow.Input() && !Ui()->RenderOnly() && Selected >= 0 && Selected != Current)
					g_Config.m_QmHudIslandGlow = Selected;
			}
			if(const auto AlbumRows = SettingsDependentRows::Reveal("island-glow-album", this, Flow, g_Config.m_QmHudIslandGlow != 0))
			{
				DeclaredCheckbox(Content, LineHeight, ui_token::settings::SubRowGap(LineSpacing), &g_Config.m_QmHudIslandGlowAlbum, "Match album cover colors", Localize("Match album cover colors"), &g_Config.m_QmHudIslandGlowAlbum);
			}
		}
	}
}

void CMenus::RenderQmHudTimersContent(CUIRect &Content)
{
	CSettingsContentLayoutFlow Flow(Content);
	const auto &Metrics = CurrentSettingsContentMetrics();
	const float LineHeight = Metrics.m_LineHeight;
	const float LineSpacing = Metrics.m_LineSpacing;
	const auto DeclaredCheckbox = [&](float Gap, const void *pId, const char *pTextId, const char *pText, int *pValue) {
		CUIRect Row;
		return Flow.Control(pTextId, LineHeight, Row, Gap) && RenderQmHudCheckbox(Row, LineHeight, 0.0f, pId, pTextId, pText, pValue);
	};

	// 钩子倒计时是独立开关：钩住玩家时在钩链中点显示倒计时环。
	DeclaredCheckbox(ui_token::settings::RowGap(LineSpacing), &g_Config.m_QmHookCountdown, "Enable hook countdown", Localize("Enable hook countdown"), &g_Config.m_QmHookCountdown);
	if(const auto HookCountdownRows = SettingsDependentRows::Reveal("hook-countdown", this, Flow, g_Config.m_QmHookCountdown))
	{
		// 尺寸：50%–200%，与 HUD 其它百分比配置同一口径。
		CUIRect SizeRow;
		if(Flow.Control("qmclient-hook-countdown-size", Metrics.m_LineHeight, SizeRow, ui_token::settings::SubRowGap(LineSpacing)))
		{
			CUIRect SizeLabel, SizeControl;
			SplitSettingsControlRow(SizeRow, Metrics, &SizeLabel, &SizeControl);
			DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_HUD, QMCLIENT_SETTINGS_TAB_HUD, "qmclient-hook-countdown-size-label", &SizeLabel, Localize("Hook countdown size"), Metrics.m_BodySize, TEXTALIGN_ML, {}, (int)SizeLabel.w);
			static int s_HookCountdownSizeId;
			RenderQmSettingsSliderWithValueInput(&s_HookCountdownSizeId, SizeControl, &g_Config.m_QmHookCountdownSize, 50, 200, "%", Ui()->RenderOnly());
		}

		// 环色是三段色阶（普通 / 警告 / 紧急），三段并排占一行：同一组颜色横向排开，
		// 既省掉两行高度，也能一眼看出它们是同一条时间轴上的颜色。
		// 无限钩是另一套彩虹色，这里只管普通钩的进度环。
		{
			CUIRect ColorRow;
			if(Flow.Control("qmclient-hook-countdown-colors", Metrics.m_ButtonHeight, ColorRow, ui_token::settings::SubRowGap(LineSpacing)))
			{
				CUIRect ColorLabel, ColorControls;
				SplitSettingsControlRow(ColorRow, Metrics, &ColorLabel, &ColorControls);
				DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_HUD, QMCLIENT_SETTINGS_TAB_HUD, "qmclient-hook-countdown-colors-label", &ColorLabel, Localize("Hook countdown colors"), Metrics.m_BodySize, TEXTALIGN_ML, {}, (int)ColorLabel.w);
				const float SwatchGap = std::min(ui_token::spacing::XS * Metrics.m_UiScale, ColorControls.w / 3.0f);
				const float SwatchWidth = std::max(0.0f, ColorControls.w - SwatchGap * 2.0f) / 3.0f;
				unsigned int *apStageColors[] = {&g_Config.m_QmHookCountdownColor, &g_Config.m_QmHookCountdownWarningColor, &g_Config.m_QmHookCountdownUrgentColor};
				for(int Stage = 0; Stage < 3; ++Stage)
				{
					CUIRect Swatch = ColorControls;
					Swatch.x += (SwatchWidth + SwatchGap) * Stage;
					Swatch.w = SwatchWidth;
					DoButton_ColorPicker(&Swatch, apStageColors[Stage], false);
				}
			}
		}

		// 无限钩的指示样式：∞ 符号或圆环，两者都用同一套彩虹流动色。
		CUIRect StyleRow;
		if(Flow.Control("qmclient-hook-countdown-endless-style", Metrics.m_LineHeight, StyleRow, ui_token::settings::SubRowGap(LineSpacing)))
		{
			CUIRect StyleLabel, StyleControl;
			SplitSettingsControlRow(StyleRow, Metrics, &StyleLabel, &StyleControl);
			DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_HUD, QMCLIENT_SETTINGS_TAB_HUD, "qmclient-hook-countdown-endless-style-label", &StyleLabel, Localize("Endless hook indicator"), Metrics.m_BodySize, TEXTALIGN_ML, {}, (int)StyleLabel.w);
			// 两个选项互斥：点哪个就把配置设成对应档位。
			int InfinityStyle = g_Config.m_QmHookCountdownEndlessStyle == 0 ? 1 : 0;
			int RingStyle = g_Config.m_QmHookCountdownEndlessStyle == 1 ? 1 : 0;
			static CButtonContainer s_InfinityStyleId;
			static CButtonContainer s_RingStyleId;
			CUIRect InfinityButton, RingButton;
			StyleControl.VSplitMid(&InfinityButton, &RingButton, ui_token::spacing::XS * Metrics.m_UiScale);
			const bool RenderOnly = Ui()->RenderOnly();
			if(DoSettingsButton_Menu(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_HUD, QMCLIENT_SETTINGS_TAB_HUD, &s_InfinityStyleId, "qmclient-hook-countdown-style-infinity", Localize("Infinity symbol"), InfinityStyle, &InfinityButton, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::BASE) && !RenderOnly)
				g_Config.m_QmHookCountdownEndlessStyle = 0;
			if(DoSettingsButton_Menu(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_HUD, QMCLIENT_SETTINGS_TAB_HUD, &s_RingStyleId, "qmclient-hook-countdown-style-ring", Localize("Rainbow ring"), RingStyle, &RingButton, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::BASE) && !RenderOnly)
				g_Config.m_QmHookCountdownEndlessStyle = 1;
		}
	}

	// 开关倒计时：总开关决定是否显示，两个位置开关决定显示在跟随 Tee 的圆环上还是灵动岛里，可同时勾选。
	const bool CountdownChanged = DeclaredCheckbox(ui_token::settings::RowGap(LineSpacing), &g_Config.m_QmSwitchCountdown, "Enable switch countdown", Localize("Enable switch countdown"), &g_Config.m_QmSwitchCountdown);
	if(const auto SwitchCountdownRows = SettingsDependentRows::Reveal("switch-countdown", this, Flow, g_Config.m_QmSwitchCountdown))
	{
		int FollowTee = QmHudSwitchCountdownShowsFollowTee(g_Config.m_QmSwitchCountdownMode) ? 1 : 0;
		int MediaIsland = QmHudSwitchCountdownShowsMediaIsland(g_Config.m_QmSwitchCountdownMode) ? 1 : 0;
		const int CurrentMode = std::clamp(g_Config.m_QmSwitchCountdownMode, static_cast<int>(EQmSwitchCountdownMode::FOLLOW_TEE), static_cast<int>(EQmSwitchCountdownMode::BOTH));
		bool LocationChanged = false;

		// 位置开关不绑定配置项，用固定地址当按钮 ID，避免取栈变量地址导致 ID 漂移。
		// 控件 id 的权威定义已随卡片目录迁至 QmUi/cards/QmCardCatalogHud.cpp（内部头提供取用入口），
		// 渲染路径与卡片路径必须共用同一组 id，否则同一次点击会被两条路径各处理一次。
		LocationChanged |= DeclaredCheckbox(ui_token::settings::SubRowGap(LineSpacing), qm_card_catalog::SwitchCountdownFollowTeeId(), "qmclient-switch-countdown-follow-tee", Localize("Follow Tee"), &FollowTee);
		LocationChanged |= DeclaredCheckbox(ui_token::settings::SubRowGap(LineSpacing), qm_card_catalog::SwitchCountdownMediaIslandId(), "qmclient-switch-countdown-media-island", Localize("Show in Dynamic Island"), &MediaIsland);

		if(CountdownChanged || LocationChanged)
		{
			// 两个位置都不勾时倒计时无处可显示，直接关掉总开关，避免界面与渲染结果互相打架。
			if(FollowTee == 0 && MediaIsland == 0)
			{
				g_Config.m_QmSwitchCountdown = 0;
				FollowTee = 0;
				MediaIsland = 1;
			}
			g_Config.m_QmSwitchCountdownMode = QmHudSwitchCountdownModeFromLocations(FollowTee != 0, MediaIsland != 0, CurrentMode);
		}
	}
}

void CMenus::RenderQmHudLyricsContent(CUIRect &Content, float LineHeight, float LineSpacing, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	// 行距由行自己声明（声明阶段记到上一行末尾），行后不再补 Space。
	const auto DeclaredCheckbox = [&](CUIRect &, float Height, float Spacing, const void *pId, const char *pTextId, const char *pText, int *pValue) {
		CUIRect Row;
		return Flow.Control(pTextId, Height, Row, Spacing) && RenderQmHudCheckbox(Row, Height, 0.0f, pId, pTextId, pText, pValue);
	};
	DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmLyricsEnable, "Enable lyrics", Localize("Enable lyrics"), &g_Config.m_QmLyricsEnable);
	const auto LyricsRows = SettingsDependentRows::Reveal("lyrics-enabled", this, Flow, g_Config.m_QmLyricsEnable != 0);
	if(!LyricsRows)
		return;

	const auto Active = GameClient()->m_MusicAppWatcher.ActiveSource();
	CUIRect Preview;
	if(Flow.Control("qm-world-lyrics-preview", LineHeight * 4.0f, Preview, ui_token::settings::RowGap(LineSpacing)) &&
		Flow.Drawing() && !PrewarmOnly && g_Config.m_QmLyricsEnable)
	{
		ui_widget::RenderSettingsPreviewBox(Ui(), Preview, 0.0f, [&](CUi *, const CUIRect &ContentRect) {
			GameClient()->m_LyricsPresentation.RenderWorldLyricsPreview(ContentRect);
		});
	}
	// 唱歌行自带从属的按键绑定行：只有开启唱歌后才出现，直接读写 +qm_sing 绑定。
	DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_HUD, QMCLIENT_SETTINGS_TAB_HUD, Content,
		{
			{&g_Config.m_QmWorldLyrics, "World lyrics", Localize("World lyrics"), nullptr, 0, Localize("Show floating lyrics in the map")},
			{&g_Config.m_QmSinging, "Singing", Localize("Singing"), nullptr, 0, Localize("Double-tap the bound key within 400 ms to send the current lyric to public chat")},
		},
		CurrentSettingsContentMetrics(), !PrewarmOnly);
	if(const auto SingingKeyRows = SettingsDependentRows::Reveal("lyrics-singing-key", this, Flow, g_Config.m_QmSinging))
	{
		static CButtonContainer s_ReaderButtonSingingKey, s_ClearButtonSingingKey;
		CUIRect Row, LabelColumn, ControlColumn;
		if(Flow.Control("qm-lyrics-singing-key", LineHeight, Row, ui_token::settings::SubRowGap(LineSpacing)))
		{
			SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
			RenderQmHudLabel("qm-lyrics-singing-key", &LabelColumn, Localize("Singing key"), CurrentSettingsContentMetrics().m_BodySize);
			const CBindSlot Bind = QmLookupCommandBind(GameClient()->m_Binds, "+qm_sing");
			const auto Result = GameClient()->m_KeyBinder.DoKeyReader(&s_ReaderButtonSingingKey, &s_ClearButtonSingingKey, &ControlColumn, Bind, false);
			if(Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly() && Result.m_Bind != Bind)
				GameClient()->m_Binds.Rebind(Bind, Result.m_Bind, "+qm_sing");
		}
	}
	DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_HUD, QMCLIENT_SETTINGS_TAB_HUD, Content,
		{
			{&g_Config.m_QmHumming, "Humming", Localize("Humming"), nullptr, 0, Localize("Send three consecutive lyrics to public chat at random intervals of 360 to 1200 seconds, with 3 seconds between lines. Successfully sending a lyric with Singing cancels pending humming lines and restarts the random wait")},
		},
		CurrentSettingsContentMetrics(), !PrewarmOnly);
	if(const auto KugouActionsRows = SettingsDependentRows::Reveal("kugou-actions", this, Flow, Active == EQmMusicSource::KUGOU))
	{
		CUIRect Row, SetupButton, RestoreButton;
		if(Flow.Control("hud-lyrics-kugou-actions", CurrentSettingsContentMetrics().m_LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		{
			static ui_widget::SSettingsActionGroupState s_KugouActionWidths;
			const char *apActionLabels[] = {Localize("Set up Kugou lyrics"), Localize("Restore Kugou files")};
			const auto Actions = ui_widget::PrepareSettingsActionGroup(*Ui(), s_KugouActionWidths, Row, apActionLabels, 2, CurrentSettingsContentMetrics());
			SetupButton = Actions.m_aButtons[0];
			RestoreButton = Actions.m_aButtons[1];
			static CButtonContainer s_KugouSetup, s_KugouRestore;
			const bool Setup = DoSettingsButton_Menu(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_HUD, QMCLIENT_SETTINGS_TAB_HUD, &s_KugouSetup, "qmclient-kugou-setup", Localize("Set up Kugou lyrics"), 0, &SetupButton, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::BASE);
			const bool Restore = DoSettingsButton_Menu(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_HUD, QMCLIENT_SETTINGS_TAB_HUD, &s_KugouRestore, "qmclient-kugou-restore", Localize("Restore Kugou files"), 0, &RestoreButton, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::BASE);
			// 预热和只读布局阶段只绘制按钮，安装文件操作由 helper 再次明确确认。
			if(!PrewarmOnly && !Ui()->RenderOnly() && (Setup || Restore))
				GameClient()->m_MusicLyricsIntegration.RunKugouSetup(Restore);
		}
	}
	const bool ShowLyricsSource = Active == EQmMusicSource::NETEASE || Active == EQmMusicSource::QQMUSIC;
	if(const auto SourceRows = SettingsDependentRows::Reveal("lyrics-source", this, Flow, ShowLyricsSource))
	{
		CUIRect Row;
		if(Flow.Control("lyrics-source-update", LineHeight, Row) && Flow.Drawing() && ShowLyricsSource)
		{
			const bool Netease = Active == EQmMusicSource::NETEASE;
			const char *pPlayer = Netease ? Localize("NetEase Cloud Music") : Localize("QQ Music");
			const int Age = Netease ? GameClient()->m_SystemMediaControls.NeteaseSnapshotAgeSeconds() : GameClient()->m_MusicLyricsIntegration.SnapshotAgeSeconds();
			char aTime[128];
			if(Age < 0)
				str_copy(aTime, Localize("No data"));
			else
				str_format(aTime, sizeof(aTime), Localize("Updated %d s ago"), Age);
			char aSource[256];
			str_format(aSource, sizeof(aSource), "%s · %s", pPlayer, aTime);
			RenderQmHudLabel("lyrics-source-update", &Row, aSource, CurrentSettingsContentMetrics().m_BodySize);
		}
	}
	if(const auto HookStatusRows = SettingsDependentRows::Reveal("hook-status", this, Flow, ShowLyricsSource || Active == EQmMusicSource::KUGOU || Active == EQmMusicSource::NONE))
	{
		CUIRect Row;
		if(Flow.Control("qmclient-music-hook-status", CurrentSettingsContentMetrics().m_LineHeight, Row, ui_token::settings::RowGap(LineSpacing)) && Flow.Drawing())
		{
			char aStatus[512] = {};
			if(ShowLyricsSource)
				GameClient()->m_LyricsPresentation.DescribeLyrics(aStatus, sizeof(aStatus));
			else if(Active == EQmMusicSource::NONE)
				str_copy(aStatus, Localize("Waiting for a supported player to start playback"));
			else
				GameClient()->m_MusicLyricsIntegration.GetStatus(aStatus, sizeof(aStatus));
			RenderQmHudLabel("qmclient-music-hook-status", &Row, aStatus, CurrentSettingsContentMetrics().m_BodySize);
		}
	}
	if(const auto SpotifyLyricsRevealScope = SettingsDependentRows::Reveal("spotify-lyrics", this, Flow, Active == EQmMusicSource::SPOTIFY))
	{
		static CLineInput s_SpotifySpDc(g_Config.m_QmSpotifySpDc, sizeof(g_Config.m_QmSpotifySpDc));
		CUIRect Row, LabelColumn, InputColumn;
		if(Flow.Control("qmclient-lyrics-spotify-sp-dc", CurrentSettingsContentMetrics().m_LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		{
			SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &InputColumn);
			RenderQmHudLabel("qmclient-lyrics-spotify-sp-dc", &LabelColumn, "spotify_ck", CurrentSettingsContentMetrics().m_BodySize);
			static ui_widget::SPasswordFieldState s_SpotifySpDcState;
			IUiContext TextInputCtx = SettingsUiContext("settings_qmclient_lyrics_spotify_text_inputs");
			ui_widget::SPasswordFieldOptions SpDcOptions;
			SpDcOptions.m_pPlaceholder = Localize("Paste sp_dc from Spotify web cookies");
			SpDcOptions.m_FontSize = CurrentSettingsContentMetrics().m_BodySize;
			ui_widget::PasswordField(TextInputCtx, &s_SpotifySpDc, InputColumn, &s_SpotifySpDcState, SpDcOptions);
		}
	}
	// LX Music 由本机 HTTP 轮询，正常连接状态不再占一行正文；只有需要开启开放 API 时给出操作按钮。
	if(const auto LxOptionsRows = SettingsDependentRows::Reveal("lx-options", this, Flow, Active == EQmMusicSource::LX_MUSIC))
	{
		CUIRect Row;
		// 开放 API 已开启时不再显示按钮:点它只会得到「已经是开启状态」。
		// 写入动作必须由用户触发,因为 LX 退出时会覆盖配置文件。
		if(const auto SetupRows = SettingsDependentRows::Reveal("lx-api-setup", this, Flow, GameClient()->m_LxMusicIntegration.NeedsOpenApiSetup()))
		{
			if(Flow.Control("qmclient-lyrics-lxmusic-enable-api", CurrentSettingsContentMetrics().m_LineHeight, Row))
			{
				static CButtonContainer s_LxEnableApi;
				if(DoSettingsButton_Menu(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_HUD, QMCLIENT_SETTINGS_TAB_HUD,
					   &s_LxEnableApi, "qmclient-lyrics-lxmusic-enable-api", Localize("Turn on LX Music open API"), 0, &Row,
					   BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::BASE) &&
					!PrewarmOnly && !Ui()->RenderOnly())
					GameClient()->m_LxMusicIntegration.EnableOpenApi();
			}
			Flow.Space(LineSpacing);
		}
	}
	// 个性调整统一放在卡片最底部，即使上方还有来源相关的操作或状态行。
	float SectionReveal = 0.0f;
	if(qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, Content, "qm:lyrics", CurrentSettingsContentMetrics(), &SectionReveal, PrewarmOnly || Ui()->RenderOnly()))
	{
		const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);
		DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmLyricsInMediaIsland, "Show lyrics in Dynamic Island", Localize("Show lyrics in Dynamic Island"), &g_Config.m_QmLyricsInMediaIsland);
		DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmLyricsSeparateIsland, "Separate Dynamic Island", Localize("Separate Dynamic Island"), &g_Config.m_QmLyricsSeparateIsland);
		DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmLyricsIslandFollowWidth, "Follow main island width", Localize("Follow main island width"), &g_Config.m_QmLyricsIslandFollowWidth);
		const auto Choice = [&](const char *pId, const char *pLabel, int &Value, CUi::SDropDownState &State, CScrollRegion &Scroll, const auto &aNames) {
			CUIRect Row;
			if(!Flow.Control(pId, CurrentSettingsContentMetrics().m_LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
				return;
			CUIRect Label, Control;
			SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &Label, &Control);
			RenderQmHudLabel(pId, &Label, pLabel, CurrentSettingsContentMetrics().m_BodySize);
			State.m_SelectionPopupContext.m_pScrollRegion = &Scroll;
			const int Selected = DoSettingsDropDown(&Control, Value, aNames, std::size(aNames), State, {}, &Value, nullptr, &Row);
			if(Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly() && Selected >= 0)
				Value = Selected;
		};
		const char *apLanguages[] = {Localize("Original only"), Localize("Translation only"), Localize("Original and translation")};
		const char *apStyles[] = {Localize("Karaoke shimmer"), Localize("Soft reveal"), Localize("Classic float")};
		const char *apColors[] = {Localize("Classic ice blue"), Localize("Bright orange gradient"), Localize("Cherry pink gradient"),
			Localize("Mint green gradient"), Localize("Violet gradient")};
		static_assert(std::size(apColors) == std::size(ui_token::world_lyrics::PALETTES));
		const char *apAnchors[] = {Localize("Stay in the map"), Localize("Gently follow the camera")};
		const char *apLayers[] = {Localize("Above foreground"), Localize("Depth background")};
		static CUi::SDropDownState s_Language, s_Style, s_Color, s_Anchor, s_Layer;
		static CScrollRegion s_LanguageScroll, s_StyleScroll, s_ColorScroll, s_AnchorScroll, s_LayerScroll;
		Choice("qmclient-lyrics-language", Localize("Lyrics language"), g_Config.m_QmLyricsLanguage, s_Language, s_LanguageScroll, apLanguages);
		Choice("qm-world-lyrics-style", Localize("World lyrics style"), g_Config.m_QmWorldLyricsStyle, s_Style, s_StyleScroll, apStyles);
		Choice("qm-world-lyrics-color", Localize("World lyrics color"), g_Config.m_QmWorldLyricsColor, s_Color, s_ColorScroll, apColors);
		const auto Slider = [&](const char *pId, const char *pLabel, int &Value, int Min, int Max, const char *pSuffix = "") {
			CUIRect Row;
			if(!Flow.Control(pId, CurrentSettingsContentMetrics().m_LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
				return;
			CUIRect Label, Control;
			SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &Label, &Control);
			RenderQmHudLabel(pId, &Label, pLabel, CurrentSettingsContentMetrics().m_BodySize);
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&Value, &Row, &Value, &Label);
			RenderQmSettingsSliderWithValueInput(&Value, Control, &Value, Min, Max, pSuffix, PrewarmOnly);
		};
		Slider("qm-world-lyrics-opacity", Localize("World lyrics opacity"), g_Config.m_QmWorldLyricsOpacity, 0, 100, "%");
		Choice("qm-world-lyrics-anchor", Localize("World lyrics anchor"), g_Config.m_QmWorldLyricsAnchor, s_Anchor, s_AnchorScroll, apAnchors);
		Slider("qm-world-lyrics-offset-x", Localize("World lyrics horizontal offset"), g_Config.m_QmWorldLyricsOffsetX, -400, 400);
		Slider("qm-world-lyrics-offset-y", Localize("World lyrics height above center"), g_Config.m_QmWorldLyricsOffsetY, -300, 300);
		Slider("qm-world-lyrics-player-gap", Localize("World lyrics player gap (0 = off)"), g_Config.m_QmWorldLyricsPlayerGap, 0, 200);
		Choice("qm-world-lyrics-layer", Localize("World lyrics layer"), g_Config.m_QmWorldLyricsLayer, s_Layer, s_LayerScroll, apLayers);
		DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmWorldLyricsEffects, "World lyrics atmosphere", Localize("World lyrics atmosphere"), &g_Config.m_QmWorldLyricsEffects);
	}
}

void CMenus::RenderQmHudNotificationsContent(CUIRect &Content, const SSettingsContentMetrics &Metrics, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	// 行距由行自己声明（声明阶段记到上一行末尾），行后不再补 Space，卡底不会多留一档。
	const auto DeclaredCheckbox = [&](CUIRect &, float Height, float Spacing, const void *pId, const char *pTextId, const char *pText, int *pValue) {
		CUIRect Row;
		return Flow.Control(pTextId, Height, Row, Spacing) && RenderQmHudCheckbox(Row, Height, 0.0f, pId, pTextId, pText, pValue);
	};
	const float LineHeight = Metrics.m_LineHeight;
	const float BodySize = Metrics.m_BodySize;
	const float LineSpacing = Metrics.m_LineSpacing;
	DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmHudNotificationsEnabled, "Enable HUD notification bar", Localize("Enable HUD notification bar"), &g_Config.m_QmHudNotificationsEnabled);
	if(const auto EnabledRows = SettingsDependentRows::Reveal("hud-notifications-enabled", this, Flow, g_Config.m_QmHudNotificationsEnabled != 0))
	{
		DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmHudNotificationsSystem, "Take over server information", Localize("Take over server information"), &g_Config.m_QmHudNotificationsSystem);
		// 服务器消息类别是「接管服务器信息」的从属行；关闭时只收起这一组，
		// Echo 与「个性调整」保持同级，不能跟着短暂隐藏。
		if(const auto SystemRows = SettingsDependentRows::Reveal("hud-notifications-system", this, Flow, g_Config.m_QmHudNotificationsSystem != 0))
		{
			DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_HUD, QMCLIENT_SETTINGS_TAB_HUD, Content,
				{
					{&g_Config.m_QmHudNotificationsShowPrompts, "Take over important server prompts", Localize("Take over important server prompts")},
					{&g_Config.m_QmHudNotificationsShowUnknown, "Take over unknown server messages", Localize("Take over unknown server messages")},
					{&g_Config.m_QmHudNotificationsShowBasicInfo, "Take over basic server information", Localize("Take over basic server information")},
					{&g_Config.m_QmHudNotificationsShowHelpInfo, "Take over server help and usage messages", Localize("Take over server help and usage messages")},
				},
				Metrics, !PrewarmOnly);
		}
		DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmHudNotificationsEcho, "Take over Echo messages", Localize("Take over Echo messages"), &g_Config.m_QmHudNotificationsEcho);

		// 外观细调走公共「个性调整」折叠组件：展开状态存 qm_expanded_sections，
		// 与其它卡片共用同一套动画、裁切与持久化。
		float SectionReveal = 0.0f;
		if(qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, Content, "qm:hud_notifications", CurrentSettingsContentMetrics(), &SectionReveal, PrewarmOnly || Ui()->RenderOnly()))
		{
			const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);
			CUIRect Row, LabelColumn, ControlColumn;
			static CButtonContainer s_QmHudNotificationBgColorId;
			{
				CUIRect ColorRow;
				if(Flow.Control("hud-QmHudNotificationsBgColor", CurrentSettingsContentMetrics().m_ButtonHeight, ColorRow, ui_token::settings::RowGap(CurrentSettingsContentMetrics().m_LineSpacing)))
				{
					DoLine_ColorPicker(&s_QmHudNotificationBgColorId, Metrics, &ColorRow, Localize("Notification background"), &g_Config.m_QmHudNotificationsBgColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmHudNotificationsBgColor, true)), false, nullptr, true);
				}
			}

			if(Flow.Control("qmclient-notifications-popup-animation", CurrentSettingsContentMetrics().m_LineHeight, Row, ui_token::settings::RowGap(CurrentSettingsContentMetrics().m_LineSpacing)))
			{
				SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
				RenderQmHudLabel("qmclient-notifications-popup-animation", &LabelColumn, Localize("Popup animation"), BodySize);
				const char *apHudNotificationAnimDropDownNames[] = {Localize("Fade and slide"), Localize("Fade only"), Localize("No animation")};
				static CUi::SDropDownState s_HudNotificationAnimDropDownState;
				static CScrollRegion s_HudNotificationAnimDropDownScrollRegion;
				s_HudNotificationAnimDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_HudNotificationAnimDropDownScrollRegion;
				const int AnimSelectedNew = DoSettingsDropDown(&ControlColumn, g_Config.m_QmHudNotificationsAnimType, apHudNotificationAnimDropDownNames, std::size(apHudNotificationAnimDropDownNames), s_HudNotificationAnimDropDownState, {}, &g_Config.m_QmHudNotificationsAnimType, nullptr, &Row);
				if(g_Config.m_QmHudNotificationsAnimType != AnimSelectedNew)
					g_Config.m_QmHudNotificationsAnimType = AnimSelectedNew;
			}

			auto RenderValue = [&](const char *pTextId, const char *pText, const void *pInputId, int *pValue, int MinValue, int MaxValue, const char *pSuffix = "") {
				if(Flow.Control(pTextId, CurrentSettingsContentMetrics().m_LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
				{
					SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
					RenderQmHudLabel(pTextId, &LabelColumn, Localize(pText), BodySize);
					GameClient()->m_Tooltips.DoSettingsToolTipForConfig(pInputId, &Row, pValue, &LabelColumn);
					RenderQmSettingsSliderWithValueInput(pInputId, ControlColumn, pValue, MinValue, MaxValue, pSuffix, PrewarmOnly);
				}
			};
			static int s_QmHudNotificationHoldInputId;
			static int s_QmHudNotificationTextSizeInputId;
			static int s_QmHudNotificationMaxVisibleInputId;
			static int s_QmHudNotificationEdgeMarginInputId;
			RenderValue("qmclient-notifications-hold-time", "Notification hold time", &s_QmHudNotificationHoldInputId, &g_Config.m_QmHudNotificationsHoldMs, 500, 10000, "ms");
			RenderValue("qmclient-notifications-text-size", "Notification text size", &s_QmHudNotificationTextSizeInputId, &g_Config.m_QmHudNotificationsTextSize, 1, 24);
			RenderValue("qmclient-notifications-max-visible", "Max visible notifications", &s_QmHudNotificationMaxVisibleInputId, &g_Config.m_QmHudNotificationsMaxVisible, 1, 8);
			RenderValue("qmclient-notifications-edge-margin", "Edge margin", &s_QmHudNotificationEdgeMarginInputId, &g_Config.m_QmHudNotificationsEdgeMargin, 0, 32);
		}
	}
}

void CMenus::RenderQmHudCoordsContent(CUIRect &Content, const SSettingsContentMetrics &Metrics, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	const float LineHeight = Metrics.m_LineHeight;
	const float BodySize = Metrics.m_BodySize;
	const float LineSpacing = Metrics.m_LineSpacing;
	CUIRect Row, LabelCol, ControlCol;
	auto DoQmSettingsCheckboxAuto = [this](const void *pId, const char *pTextId, const char *pText, int *pValue, CUIRect *pRect, float) {
		Ui()->DoConfigTooltip(pId, pRect, pValue);
		const char *pOverrideTooltip = TemporaryOverrideTooltip(pValue);
		SLabelProperties LabelProps;
		if(pOverrideTooltip != nullptr)
		{
			LabelProps.SetColor(ui_token::color::TEXT_DISABLED);
			// 灰化行不占 hover，补一次只读的按钮逻辑让提示能激活（返回值丢弃，不写值）。
			if(!Ui()->RenderOnly())
			{
				Ui()->DoButtonLogic(pId, 0, pRect, BUTTONFLAG_NONE);
				GameClient()->m_Tooltips.DoToolTip(pId, pRect, pOverrideTooltip);
			}
		}
		const bool Changed = DoSettingsButton_CheckBox(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_HUD, QMCLIENT_SETTINGS_TAB_HUD, pId, pTextId, pText, *pValue, pRect, LabelProps, pOverrideTooltip == nullptr) != 0;
		if(Changed)
			*pValue ^= 1;
		return Changed;
	};
	auto DoQmSettingsLabel = [this](const char *pTextId, CUIRect *pRect, const char *pText, float FontSize) {
		RenderQmHudLabel(pTextId, pRect, pText, FontSize);
	};

	if(Flow.Control("Show own coordinates", CurrentSettingsContentMetrics().m_LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
	{
		DoQmSettingsCheckboxAuto(&g_Config.m_QmNameplateCoordsOwn, "Show own coordinates", Localize("Show own coordinates"), &g_Config.m_QmNameplateCoordsOwn, &Row, LineHeight);
	}

	if(Flow.Control("Show other players' coordinates", CurrentSettingsContentMetrics().m_LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
	{
		DoQmSettingsCheckboxAuto(&g_Config.m_QmNameplateCoords, "Show other players' coordinates", Localize("Show other players' coordinates"), &g_Config.m_QmNameplateCoords, &Row, LineHeight);
	}

	if(Flow.Control("Show X", CurrentSettingsContentMetrics().m_LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
	{
		DoQmSettingsCheckboxAuto(&g_Config.m_QmNameplateCoordX, "Show X", Localize("Show X"), &g_Config.m_QmNameplateCoordX, &Row, LineHeight);
	}

	if(Flow.Control("Show Y", CurrentSettingsContentMetrics().m_LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
	{
		DoQmSettingsCheckboxAuto(&g_Config.m_QmNameplateCoordY, "Show Y", Localize("Show Y"), &g_Config.m_QmNameplateCoordY, &Row, LineHeight);
	}

	if(Flow.Control("X alignment hint with me", CurrentSettingsContentMetrics().m_LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
	{
		DoQmSettingsCheckboxAuto(&g_Config.m_QmNameplateCoordXAlignHint, "X alignment hint with me", Localize("X alignment hint with me"), &g_Config.m_QmNameplateCoordXAlignHint, &Row, LineHeight);
	}

	if(Flow.Control("qm-speedup-reverse-hint", LineHeight, Row, ui_token::settings::SectionGap(LineSpacing)))
	{
		DoQmSettingsCheckboxAuto(&g_Config.m_QmSpeedupReverseHint, "qm-speedup-reverse-hint", Localize("Speedup reverse hint"), &g_Config.m_QmSpeedupReverseHint, &Row, LineHeight);
	}

	if(const auto SpeedupReverseRows = SettingsDependentRows::Reveal("speedup-reverse", this, Flow, g_Config.m_QmSpeedupReverseHint != 0))
	{
		if(Flow.Control("qm-speedup-reverse-mode", LineHeight, Row, ui_token::settings::SubRowGap(LineSpacing)))
		{
			SplitSettingsControlRow(Row, Metrics, &LabelCol, &ControlCol);
			DoQmSettingsLabel("qm-speedup-reverse-mode", &LabelCol, Localize("Pass threshold"), BodySize);
			const char *apChoices[] = {Localize("Stable", "Speedup reverse hint"), Localize("Minimum", "Speedup reverse hint"), Localize("Range", "Speedup reverse hint")};
			static CButtonContainer s_aChoices[std::size(apChoices)];
			const int Current = g_Config.m_QmSpeedupReverseMode;
			const int Selected = DoSegmentedChoice(s_aChoices, apChoices, std::size(apChoices), Current, ControlCol, ui_token::radius::BASE, nullptr, BodySize, &g_Config.m_QmSpeedupReverseMode);
			if(Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly() && Selected >= 0 && Selected != Current)
				g_Config.m_QmSpeedupReverseMode = Selected;
		}

		if(Flow.Control("qm-speedup-reverse-live-color", LineHeight, Row, ui_token::settings::SubRowGap(LineSpacing)))
		{
			DoQmSettingsCheckboxAuto(&g_Config.m_QmSpeedupReverseLiveColor, "qm-speedup-reverse-live-color", Localize("Live speedup label colors"), &g_Config.m_QmSpeedupReverseLiveColor, &Row, LineHeight);
		}

		if(Flow.Control("qm-speedup-reverse-alpha", LineHeight, Row, ui_token::settings::SubRowGap(LineSpacing)))
		{
			SplitSettingsControlRow(Row, Metrics, &LabelCol, &ControlCol);
			DoQmSettingsLabel("qm-speedup-reverse-alpha", &LabelCol, Localize("Speedup label opacity"), BodySize);
			static int s_SpeedupReverseAlphaId;
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&s_SpeedupReverseAlphaId, &Row, &g_Config.m_QmSpeedupReverseAlpha, &LabelCol);
			RenderQmSettingsSliderWithValueInput(&s_SpeedupReverseAlphaId, ControlCol, &g_Config.m_QmSpeedupReverseAlpha, 0, 100, "%", PrewarmOnly);
		}
	}

	float SectionReveal = 0.0f;
	if(!qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, Content, "qm:coords", Metrics, &SectionReveal, PrewarmOnly || Ui()->RenderOnly()))
		return;
	const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);

	if(Flow.Control("Strict mode", CurrentSettingsContentMetrics().m_LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
	{
		DoQmSettingsCheckboxAuto(&g_Config.m_QmNameplateCoordXAlignHintStrict, "Strict mode", Localize("Strict mode"), &g_Config.m_QmNameplateCoordXAlignHintStrict, &Row, LineHeight);
	}

	if(Flow.Control("qmclient-show-coordinates-detection-time", CurrentSettingsContentMetrics().m_LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
	{
		SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelCol, &ControlCol);
		DoQmSettingsLabel("qmclient-show-coordinates-detection-time", &LabelCol, Localize("Detection time"), BodySize);
		static int s_CoordXAlignHintWindowSliderId;
		ui_widget::SNumericFieldState *pState = GetSettingsNumericFieldState(&s_CoordXAlignHintWindowSliderId);
		ui_widget::SNumericFieldOptions Options;
		Options.m_pSuffix = "ms";
		Options.m_FontSize = BodySize;
		Options.m_ValueStep = 100;
		IUiContext InputCtx;
		InputCtx.m_pUi = Ui();
		InputCtx.m_pAnim = PrewarmOnly ? nullptr : &GameClient()->UiRuntimeV2()->AnimRuntime();
		InputCtx.m_pTree = PrewarmOnly ? nullptr : &GameClient()->UiRuntimeV2()->Tree();
		InputCtx.m_ScopeHash = MakeUiScopeHash("qmclient_coord_x_align_hint_window");
		InputCtx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
		const int OriginalValue = g_Config.m_QmNameplateCoordXAlignHintWindowMs;
		ui_widget::NumericField(InputCtx, pState, &s_CoordXAlignHintWindowSliderId, &g_Config.m_QmNameplateCoordXAlignHintWindowMs, 100, 3000, ControlCol, Options);
		if(PrewarmOnly || Ui()->RenderOnly())
			g_Config.m_QmNameplateCoordXAlignHintWindowMs = OriginalValue;
	}

	static CButtonContainer s_CoordXAlignHintColorId;
	{
		CUIRect ColorRow;
		if(Flow.Control("hud-QmNameplateCoordXAlignHintColor", CurrentSettingsContentMetrics().m_ButtonHeight, ColorRow, ui_token::settings::RowGap(LineSpacing)))
		{
			DoLine_ColorPicker(&s_CoordXAlignHintColorId, Metrics, &ColorRow, Localize("X alignment color"), &g_Config.m_QmNameplateCoordXAlignHintColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmNameplateCoordXAlignHintColor)), false, nullptr, false, false);
		}
	}
}

void CMenus::RenderQmHudGoresDrownBoardContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	// 行距由行自己声明（声明阶段记到上一行末尾），行后不再补 Space。
	const auto DeclaredCheckbox = [&](CUIRect &, float Height, float Spacing, const void *pId, const char *pTextId, const char *pText, int *pValue) {
		CUIRect Row;
		return Flow.Control(pTextId, Height, Row, Spacing) && RenderQmHudCheckbox(Row, Height, 0.0f, pId, pTextId, pText, pValue);
	};
	CUIRect Row, LabelColumn, ControlColumn;
	auto RenderValue = [&](const char *pTextId, const char *pText, const void *pInputId, int *pValue, int MinValue, int MaxValue, const char *pSuffix = "") {
		if(Flow.Control(pTextId, CurrentSettingsContentMetrics().m_LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		{
			SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
			RenderQmHudLabel(pTextId, &LabelColumn, Localize(pText), BodySize);
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(pInputId, &Row, pValue, &LabelColumn);
			RenderQmSettingsSliderWithValueInput(pInputId, ControlColumn, pValue, MinValue, MaxValue, pSuffix, PrewarmOnly);
		}
	};

	DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmGoresDrownBoard, "Show Gores drown board", Localize("Show Gores drown board"), &g_Config.m_QmGoresDrownBoard);
	if(const auto DrownBoardRows = SettingsDependentRows::Reveal("drown-board", this, Flow, g_Config.m_QmGoresDrownBoard))
	{
		DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmGoresDrownBoardIncludeTeam0, "Include Team 0", Localize("Include Team 0"), &g_Config.m_QmGoresDrownBoardIncludeTeam0);
		static int s_QmGoresDrownBoardMaxPlayersInputId;
		static int s_QmGoresDrownBoardOpacityInputId;
		RenderValue("qmclient-gores-drown-board-max-players", "Players shown", &s_QmGoresDrownBoardMaxPlayersInputId, &g_Config.m_QmGoresDrownBoardMaxPlayers, 1, 16);
		RenderValue("qmclient-gores-drown-board-opacity", "Card opacity", &s_QmGoresDrownBoardOpacityInputId, &g_Config.m_QmGoresDrownBoardOpacity, 0, 100, "%");
		DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmGoresDrownBoardShowTee, "Show player Tee", Localize("Show player Tee"), &g_Config.m_QmGoresDrownBoardShowTee);
	}

	DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmGoresRelativeProgress, "Show ahead/behind Tees", Localize("Show ahead/behind Tees"), &g_Config.m_QmGoresRelativeProgress);
	if(const auto RelativeRows = SettingsDependentRows::Reveal("gores-relative-progress", this, Flow, g_Config.m_QmGoresRelativeProgress))
	{
		if(Flow.Control("qmclient-gores-relative-progress-mode", CurrentSettingsContentMetrics().m_ButtonHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		{
			SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
			RenderQmHudLabel("qmclient-gores-relative-progress-mode", &LabelColumn, Localize("Display style"), BodySize);
			static CButtonContainer s_aModeButtons[2];
			const char *apModeLabels[2] = {Localize("Count"), Localize("Tee skins")};
			const int CurrentMode = std::clamp(g_Config.m_QmGoresRelativeProgressMode, 0, 1);
			const int NewMode = DoSegmentedChoice(s_aModeButtons, apModeLabels, std::size(apModeLabels), CurrentMode, ControlColumn, ui_token::radius::BASE, nullptr, BodySize, &g_Config.m_QmGoresRelativeProgressMode);
			if(NewMode != CurrentMode)
				g_Config.m_QmGoresRelativeProgressMode = NewMode;
		}
		// 「Tees per side」由「Display style」控制，紧跟其后，不能排在 Team only / Unfrozen Tees only 开关之后。
		if(const auto TeeRows = SettingsDependentRows::Reveal("gores-relative-progress-tees", this, Flow, g_Config.m_QmGoresRelativeProgressMode == 1))
		{
			static int s_QmGoresRelativeProgressMaxTeesInputId;
			RenderValue("qmclient-gores-relative-progress-max-tees", "Tees per side", &s_QmGoresRelativeProgressMaxTeesInputId, &g_Config.m_QmGoresRelativeProgressMaxTees, 1, 16);
		}
		DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmGoresRelativeProgressTeamOnly, "Team only", Localize("Team only"), &g_Config.m_QmGoresRelativeProgressTeamOnly);
		DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmGoresRelativeProgressUnfrozenOnly, "Unfrozen Tees only", Localize("Unfrozen Tees only"), &g_Config.m_QmGoresRelativeProgressUnfrozenOnly);
		static int s_QmGoresRelativeProgressOpacityInputId;
		RenderValue("qmclient-gores-relative-progress-opacity", "Panel opacity", &s_QmGoresRelativeProgressOpacityInputId, &g_Config.m_QmGoresRelativeProgressOpacity, 0, 100, "%");
	}
}
