/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "ghost.h"
#include "menus.h"
#include "motd.h"
#include "voting.h"

#include <base/color.h>
#include <base/math.h>
#include <base/perf_timer.h>

#include <engine/client/ghost.h>
#include <engine/console.h>
#include <engine/demo.h>
#include <engine/engine.h>
#include <engine/favorites.h>
#include <engine/friends.h>
#include <engine/ghost.h>
#include <engine/graphics.h>
#include <engine/http.h>
#include <engine/keys.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/shared/json.h>
#include <engine/shared/localization.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <generated/client_data.h>
#include <generated/protocol.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmListToolbar.h>
#include <game/client/QmUi/QmMotdLayout.h>
#include <game/client/QmUi/QmServerInfoGeometry.h>
#include <game/client/QmUi/QmTree.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/animstate.h>
#include <game/client/components/countryflags.h>
#include <game/client/components/qmclient/browser_status_layout.h>
#include <game/client/components/qmclient/browser_workspace_route.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/rank_demo_sort.h>
#include <game/client/components/qmclient/rank_list_controller.h>
#include <game/client/components/qmclient/rank_list_layout.h>
#include <game/client/components/qmclient/scoreboard_skin.h>
#include <game/client/components/touch_controls.h>
#include <game/client/frame_scheduler.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/client/ui_listbox.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <unordered_map>

using namespace FontIcons;
using namespace std::chrono_literals;

namespace
{
	// 游戏内菜单的确认窗：触发点只弹一次，结果在 RenderGame() / RenderRankDemo() 的帧首轮询。
	CUi::SConfirmPopupContext s_DisconnectConfirm;
	bool s_DisconnectPending = false;
	CUi::SConfirmPopupContext s_DisconnectDummyConfirm;
	bool s_DisconnectDummyPending = false;
	CUi::SConfirmPopupContext s_TurnOffEditorConfirm;
	bool s_TurnOffEditorPending = false;
	CUi::SConfirmPopupContext s_RankDemoPlayConfirm;
	bool s_RankDemoPlayPending = false;

	void LogIngamePerfStage(IClient *pClient, const char *pStage, const double DurationMs, const bool Force = false, const char *pExtra = nullptr)
	{
		QmPerfLogStage("perf/menu", pStage, DurationMs, Force, pClient, nullptr, nullptr, pExtra);
	}

	struct SUnfinishedMapsQuery
	{
		enum class EState
		{
			IDLE,
			RUNNING,
			READY,
			FAILED,
		};

		std::shared_ptr<IHttpRequest> m_pRequest;
		std::unordered_map<std::string, std::vector<std::string>> m_UnfinishedByType;
		EState m_State = EState::IDLE;

		void Reset()
		{
			if(m_pRequest)
				m_pRequest->Abort();
			m_pRequest.reset();
			m_UnfinishedByType.clear();
			m_State = EState::IDLE;
		}

		void Start(IHttp *pHttp, const char *pPlayerName)
		{
			if(!pHttp || !pPlayerName || pPlayerName[0] == '\0')
			{
				Reset();
				m_State = EState::FAILED;
				return;
			}

			Reset();
			m_State = EState::RUNNING;

			char aEncodedName[256];
			EscapeUrl(aEncodedName, sizeof(aEncodedName), pPlayerName);

			char aUrl[512];
			str_format(aUrl, sizeof(aUrl), "https://ddnet.org/players/?json2=%s", aEncodedName);

			std::shared_ptr<IHttpRequest> pRequest = HttpGet(aUrl);
			pRequest->Timeout(CTimeout{10000, 30000, 100, 10});
			pRequest->LogProgress(HTTPLOG::FAILURE);
			pRequest->FailOnErrorStatus(false);
			m_pRequest = pRequest;
			pHttp->Run(pRequest);
		}

		bool IsReady() const { return m_State == EState::READY; }
		bool IsLoading() const { return m_State == EState::RUNNING; }
		bool HasData() const { return m_State == EState::READY; }

		const std::vector<std::string> *FindType(const char *pTypeKey) const
		{
			if(!pTypeKey || pTypeKey[0] == '\0')
				return nullptr;

			auto It = m_UnfinishedByType.find(pTypeKey);
			if(It != m_UnfinishedByType.end())
				return &It->second;

			if(const char *pRest = str_startswith(pTypeKey, "DDmaX "))
			{
				char aKey[32];
				str_format(aKey, sizeof(aKey), "DDmaX.%s", pRest);
				It = m_UnfinishedByType.find(aKey);
				if(It != m_UnfinishedByType.end())
					return &It->second;
			}
			if(const char *pRest = str_startswith(pTypeKey, "DDmaX."))
			{
				char aKey[32];
				str_copy(aKey, "DDmaX ");
				str_append(aKey, pRest, sizeof(aKey));
				It = m_UnfinishedByType.find(aKey);
				if(It != m_UnfinishedByType.end())
					return &It->second;
			}
			return nullptr;
		}

		void Update()
		{
			if(!m_pRequest || !m_pRequest->Done())
				return;

			const EHttpState State = m_pRequest->State();
			if(State != EHttpState::DONE || m_pRequest->StatusCode() != 200)
			{
				Reset();
				m_State = EState::FAILED;
				return;
			}

			json_value *pRoot = m_pRequest->ResultJson();
			if(!pRoot || pRoot->type != json_object)
			{
				if(pRoot)
					json_value_free(pRoot);
				Reset();
				m_State = EState::FAILED;
				return;
			}

			const json_value *pTypes = json_object_get(pRoot, "types");
			if(pTypes == &json_value_none || pTypes->type != json_object)
			{
				json_value_free(pRoot);
				Reset();
				m_State = EState::FAILED;
				return;
			}

			for(unsigned i = 0; i < pTypes->u.object.length; ++i)
			{
				const char *pTypeName = pTypes->u.object.values[i].name;
				const json_value *pTypeObj = pTypes->u.object.values[i].value;
				if(!pTypeName || !pTypeObj || pTypeObj->type != json_object)
					continue;

				const json_value *pMaps = json_object_get(pTypeObj, "maps");
				if(pMaps == &json_value_none || pMaps->type != json_object)
					continue;

				std::vector<std::string> Unfinished;
				Unfinished.reserve(pMaps->u.object.length);
				for(unsigned j = 0; j < pMaps->u.object.length; ++j)
				{
					const char *pMapName = pMaps->u.object.values[j].name;
					const json_value *pMapObj = pMaps->u.object.values[j].value;
					if(!pMapName || !pMapObj || pMapObj->type != json_object)
						continue;

					const json_value *pFinishes = json_object_get(pMapObj, "finishes");
					int Finishes = 0;
					if(pFinishes != &json_value_none && pFinishes->type == json_integer)
						Finishes = (int)pFinishes->u.integer;
					if(Finishes == 0)
						Unfinished.emplace_back(pMapName);
				}

				m_UnfinishedByType.emplace(pTypeName, std::move(Unfinished));
			}

			json_value_free(pRoot);
			m_pRequest.reset();
			m_State = EState::READY;
		}
	};

} // namespace

void CMenus::RenderGame(CUIRect MainView)
{
	// 三处确认窗（断开、断开分身、关闭触摸控件编辑器）的结果在这里轮询：
	// 确认就调原来的回调，取消或弹窗被切页收掉时只清等待状态。
	if(s_DisconnectPending)
	{
		if(s_DisconnectConfirm.m_Result == CUi::SConfirmPopupContext::CONFIRMED)
		{
			s_DisconnectPending = false;
			PopupConfirmDisconnect();
			return;
		}
		else if(s_DisconnectConfirm.m_Result == CUi::SConfirmPopupContext::CANCELED || !Ui()->IsPopupOpen(&s_DisconnectConfirm))
			s_DisconnectPending = false;
	}
	if(s_DisconnectDummyPending)
	{
		if(s_DisconnectDummyConfirm.m_Result == CUi::SConfirmPopupContext::CONFIRMED)
		{
			s_DisconnectDummyPending = false;
			PopupConfirmDisconnectDummy();
		}
		else if(s_DisconnectDummyConfirm.m_Result == CUi::SConfirmPopupContext::CANCELED || !Ui()->IsPopupOpen(&s_DisconnectDummyConfirm))
			s_DisconnectDummyPending = false;
	}
	if(s_TurnOffEditorPending)
	{
		if(s_TurnOffEditorConfirm.m_Result == CUi::SConfirmPopupContext::CONFIRMED)
		{
			s_TurnOffEditorPending = false;
			PopupConfirmTurnOffEditor();
		}
		else if(s_TurnOffEditorConfirm.m_Result == CUi::SConfirmPopupContext::CANCELED || !Ui()->IsPopupOpen(&s_TurnOffEditorConfirm))
			s_TurnOffEditorPending = false;
	}

	CUIRect Button, ButtonBars, ButtonBar, ButtonBar2, ReplayButtonBar;
	constexpr float MenuButtonHeight = INGAME_GAME_BUTTON_HEIGHT;
	constexpr float PrimaryButtonSpacing = 5.0f;
	constexpr float DynamicButtonMinWidth = 52.0f;
	constexpr float PracticeButtonMinWidth = 32.0f;
	constexpr float AutoCameraButtonWidth = 32.0f;
	constexpr float UtilityButtonSpacingNormal = 5.0f;
	constexpr float UtilityButtonSpacingCompact = 4.0f;
	constexpr float MenuButtonPaddingNormal = MenuButtonHeight + 8.0f;
	constexpr float MenuButtonPaddingCompact = MenuButtonHeight + 2.0f;

	const float MenuButtonFontSize = IngameGameButtonMeasureFontSize();
	const auto CalcMenuButtonWidth = [&](const char *pText, float HorizontalPadding, float MinWidth) {
		const float TextWidth = pText != nullptr && pText[0] != '\0' ? TextRender()->TextWidth(MenuButtonFontSize, pText, -1, -1.0f) : 0.0f;
		return std::max(MinWidth, TextWidth + HorizontalPadding);
	};

	bool Paused = false;
	bool Spec = false;
	if(GameClient()->m_Snap.m_LocalClientId >= 0)
	{
		Paused = GameClient()->m_aClients[GameClient()->m_Snap.m_LocalClientId].m_Paused;
		Spec = GameClient()->m_aClients[GameClient()->m_Snap.m_LocalClientId].m_Spec;
	}

	const bool HasLocalInfo = GameClient()->m_Snap.m_pLocalInfo != nullptr;
	const bool SpectatorOnly = qm_mobile_spectator::Enabled();
	const bool HasGameInfo = GameClient()->m_Snap.m_pGameInfoObj != nullptr;
	const bool IsTeamPlay = GameClient()->IsTeamPlay();
	const int LocalTeam = HasLocalInfo ? GameClient()->m_Snap.m_pLocalInfo->m_Team : TEAM_SPECTATORS;
	const bool Recording = DemoRecorder(RECORDER_MANUAL)->IsRecording();
	auto &ReplayViewer = GameClient()->m_RankGhost;
	const bool ViewingReplay = ReplayViewer.IsViewModeActive();
	const char *pViewReplayLabel = ViewingReplay ? Localize("Exit replay view") : Localize("View replay");
	const bool FastPracticeEnabled = GameClient()->m_FastPractice.Enabled();

	const char *pDisconnectButtonLabel = Localize("Disconnect");
	const char *pDummyButtonLabel = Localize("Connect dummy");
	const char *pDummyButtonTextId = "ingame-game-connect-dummy";
	if(Client()->DummyConnecting())
	{
		pDummyButtonLabel = Localize("Connecting dummy");
		pDummyButtonTextId = "ingame-game-connecting-dummy";
	}
	else if(Client()->DummyConnected())
	{
		pDummyButtonLabel = Localize("Disconnect dummy");
		pDummyButtonTextId = "ingame-game-disconnect-dummy";
	}
	const char *pEditHudButtonLabel = Localize("Edit HUD");
	const char *pDemoButtonLabel = Recording ? Localize("Stop record") : Localize("Record demo");
	const char *pDemoButtonTextId = Recording ? "ingame-game-stop-record" : "ingame-game-record-demo";
	char aSaveReplayButtonLabel[64];
	str_format(aSaveReplayButtonLabel, sizeof(aSaveReplayButtonLabel), Localize("Save last %d min"), g_Config.m_ClEscReplayLengthMinutes);
	const char *pDemoMarkerButtonLabel = Localize("Mark demo");
	const char *pSpectateButtonLabel = Localize("Spectate");
	const char *pJoinRedButtonLabel = Localize("Join red");
	const char *pJoinBlueButtonLabel = Localize("Join blue");
	const char *pJoinGameButtonLabel = Localize("Join game");
	const char *pKillButtonLabel = Localize("Kill");
	const char *pPauseButtonLabel = (!Paused && !Spec) ? Localize("Pause") : Localize("Join game");
	const char *pPauseButtonTextId = (!Paused && !Spec) ? "ingame-game-pause" : "ingame-game-join-game-pause";
	const char *pFastPracticeLabel = IngamePracticeLabel(FastPracticeEnabled);
	const char *pFastPracticeTextId = FastPracticeEnabled ? "ingame-game-stop-practice" : "ingame-game-fast-practice";

	const float SpectateButtonWidth = CalcMenuButtonWidth(pSpectateButtonLabel, MenuButtonPaddingNormal, DynamicButtonMinWidth);
	const float JoinRedButtonWidth = CalcMenuButtonWidth(pJoinRedButtonLabel, MenuButtonPaddingNormal, DynamicButtonMinWidth);
	const float JoinBlueButtonWidth = CalcMenuButtonWidth(pJoinBlueButtonLabel, MenuButtonPaddingNormal, DynamicButtonMinWidth);
	const float JoinGameButtonWidth = CalcMenuButtonWidth(pJoinGameButtonLabel, MenuButtonPaddingNormal, DynamicButtonMinWidth);
	const float KillButtonWidth = CalcMenuButtonWidth(pKillButtonLabel, MenuButtonPaddingNormal, DynamicButtonMinWidth);
	const float CurrentPauseButtonWidth = CalcMenuButtonWidth(pPauseButtonLabel, MenuButtonPaddingNormal, DynamicButtonMinWidth);
	const float NormalPracticeButtonWidth = CalcMenuButtonWidth(pFastPracticeLabel, MenuButtonPaddingNormal, DynamicButtonMinWidth);
	const float CompactPracticeButtonWidth = CalcMenuButtonWidth("fp", MenuButtonPaddingCompact, PracticeButtonMinWidth);
	const float DisconnectButtonWidthNormal = CalcMenuButtonWidth(pDisconnectButtonLabel, MenuButtonPaddingNormal, DynamicButtonMinWidth);
	const float DisconnectButtonWidthCompact = CalcMenuButtonWidth(pDisconnectButtonLabel, MenuButtonPaddingCompact, DynamicButtonMinWidth);
	const float DummyButtonWidthNormal = SpectatorOnly ? 0.0f : CalcMenuButtonWidth(pDummyButtonLabel, MenuButtonPaddingNormal, DynamicButtonMinWidth);
	const float DummyButtonWidthCompact = SpectatorOnly ? 0.0f : CalcMenuButtonWidth(pDummyButtonLabel, MenuButtonPaddingCompact, DynamicButtonMinWidth);
	const float EditHudButtonWidthNormal = CalcMenuButtonWidth(pEditHudButtonLabel, MenuButtonPaddingNormal, DynamicButtonMinWidth);
	const float EditHudButtonWidthCompact = CalcMenuButtonWidth(pEditHudButtonLabel, MenuButtonPaddingCompact, DynamicButtonMinWidth);
	const float DemoButtonWidthNormal = CalcMenuButtonWidth(pDemoButtonLabel, MenuButtonPaddingNormal, DynamicButtonMinWidth);
	const float DemoButtonWidthCompact = CalcMenuButtonWidth(pDemoButtonLabel, MenuButtonPaddingCompact, DynamicButtonMinWidth);
	const float SaveReplayButtonWidthNormal = CalcMenuButtonWidth(aSaveReplayButtonLabel, MenuButtonPaddingNormal, DynamicButtonMinWidth);
	const float SaveReplayButtonWidthCompact = CalcMenuButtonWidth(aSaveReplayButtonLabel, MenuButtonPaddingCompact, DynamicButtonMinWidth);
	const float ViewReplayButtonWidthNormal = CalcMenuButtonWidth(pViewReplayLabel, MenuButtonPaddingNormal, DynamicButtonMinWidth);
	const float ViewReplayButtonWidthCompact = CalcMenuButtonWidth(pViewReplayLabel, MenuButtonPaddingCompact, DynamicButtonMinWidth);
	const float DemoMarkerButtonWidthNormal = CalcMenuButtonWidth(pDemoMarkerButtonLabel, MenuButtonPaddingNormal, DynamicButtonMinWidth);
	const float DemoMarkerButtonWidthCompact = CalcMenuButtonWidth(pDemoMarkerButtonLabel, MenuButtonPaddingCompact, DynamicButtonMinWidth);

	const bool ShowGameplayButtons = !SpectatorOnly && HasLocalInfo && HasGameInfo && !Paused && !Spec;
	const bool ShowSpectateButton = ShowGameplayButtons && LocalTeam != TEAM_SPECTATORS && !FastPracticeEnabled;
	const bool ShowJoinRedButton = ShowGameplayButtons && IsTeamPlay && LocalTeam != TEAM_RED;
	const bool ShowJoinBlueButton = ShowGameplayButtons && IsTeamPlay && LocalTeam != TEAM_BLUE;
	const bool ShowJoinGameButton = ShowGameplayButtons && !IsTeamPlay && LocalTeam != TEAM_GAME;
	const bool ShowKillButton = ShowGameplayButtons && LocalTeam != TEAM_SPECTATORS;
	const bool ShowPauseButton = !SpectatorOnly && GameClient()->m_ReceivedDDNetPlayer && HasLocalInfo && (LocalTeam != TEAM_SPECTATORS || Paused || Spec);
	const bool ShowPracticeButton = !SpectatorOnly && GameClient()->m_ReceivedDDNetPlayer && HasLocalInfo && LocalTeam != TEAM_SPECTATORS && !Paused && !Spec;
	const bool ShowAutoCameraButton = HasLocalInfo && (LocalTeam == TEAM_SPECTATORS || Paused || Spec);
	// 短时回放总开关（cl_replays）关闭时，隐藏 ESC 菜单的"保存回放"按钮
	const bool ShowSaveReplayButton = g_Config.m_ClReplays != 0;

	const float PrimaryButtonBarWidth = std::max(0.0f, MainView.w - 20.0f);
	const float UtilityButtonWidthNormal =
		DisconnectButtonWidthNormal + DummyButtonWidthNormal + EditHudButtonWidthNormal + DemoButtonWidthNormal + (ShowSaveReplayButton ? SaveReplayButtonWidthNormal : 0.0f) + DemoMarkerButtonWidthNormal + UtilityButtonSpacingNormal * ((ShowSaveReplayButton ? 5.0f : 4.0f) - (SpectatorOnly ? 1.0f : 0.0f));
	const float UtilityButtonWidthCompact =
		DisconnectButtonWidthCompact + DummyButtonWidthCompact + EditHudButtonWidthCompact + DemoButtonWidthCompact + (ShowSaveReplayButton ? SaveReplayButtonWidthCompact : 0.0f) + DemoMarkerButtonWidthCompact + UtilityButtonSpacingCompact * ((ShowSaveReplayButton ? 5.0f : 4.0f) - (SpectatorOnly ? 1.0f : 0.0f));
	const bool UseSeparateReplayButtonBar = PrimaryButtonBarWidth < UtilityButtonWidthCompact + UtilityButtonSpacingCompact + ViewReplayButtonWidthCompact;

	auto CalcPrimaryButtonsWidth = [&](bool IncludeTeamplayDDRaceButtons) {
		float Width = 0.0f;
		auto AddButtonWidth = [&](bool Show, float ButtonWidth) {
			if(!Show)
				return;
			if(Width > 0.0f)
				Width += PrimaryButtonSpacing;
			Width += ButtonWidth;
		};

		AddButtonWidth(ShowSpectateButton, SpectateButtonWidth);
		AddButtonWidth(ShowJoinRedButton, JoinRedButtonWidth);
		AddButtonWidth(ShowJoinBlueButton, JoinBlueButtonWidth);
		AddButtonWidth(ShowJoinGameButton, JoinGameButtonWidth);

		const bool ShowTeamplayDDRaceButtons = !IsTeamPlay || IncludeTeamplayDDRaceButtons;
		AddButtonWidth(ShowKillButton && ShowTeamplayDDRaceButtons, KillButtonWidth);
		AddButtonWidth(ShowPauseButton && ShowTeamplayDDRaceButtons, CurrentPauseButtonWidth);
		AddButtonWidth(ShowPracticeButton && ShowTeamplayDDRaceButtons, NormalPracticeButtonWidth);
		AddButtonWidth(ShowAutoCameraButton, AutoCameraButtonWidth);
		return Width;
	};

	bool UseCompactUtilityButtons = false;
	bool UseSecondaryUtilityButtonBar = false;
	bool ShowDDRaceButtons;
	if(g_Config.m_ClTouchControls)
	{
		ShowDDRaceButtons = MainView.w > 855.0f;
	}
	else
	{
		const float RequiredUtilityWidthNormal = UtilityButtonWidthNormal + (UseSeparateReplayButtonBar ? 0.0f : UtilityButtonSpacingNormal + ViewReplayButtonWidthNormal);
		const float RequiredUtilityWidthCompact = UtilityButtonWidthCompact + (UseSeparateReplayButtonBar ? 0.0f : UtilityButtonSpacingCompact + ViewReplayButtonWidthCompact);
		auto TryUtilityLayout = [&](float RequiredPrimaryWidth) {
			if(PrimaryButtonBarWidth >= RequiredPrimaryWidth + RequiredUtilityWidthNormal)
			{
				UseCompactUtilityButtons = false;
				UseSecondaryUtilityButtonBar = false;
				return true;
			}
			if(PrimaryButtonBarWidth >= RequiredPrimaryWidth + RequiredUtilityWidthCompact)
			{
				UseCompactUtilityButtons = true;
				UseSecondaryUtilityButtonBar = false;
				return true;
			}
			if(PrimaryButtonBarWidth >= RequiredPrimaryWidth && PrimaryButtonBarWidth >= RequiredUtilityWidthNormal)
			{
				UseCompactUtilityButtons = false;
				UseSecondaryUtilityButtonBar = true;
				return true;
			}
			if(PrimaryButtonBarWidth >= RequiredPrimaryWidth && PrimaryButtonBarWidth >= RequiredUtilityWidthCompact)
			{
				UseCompactUtilityButtons = true;
				UseSecondaryUtilityButtonBar = true;
				return true;
			}
			return false;
		};

		if(IsTeamPlay && TryUtilityLayout(CalcPrimaryButtonsWidth(true)))
		{
			ShowDDRaceButtons = true;
		}
		else
		{
			ShowDDRaceButtons = !IsTeamPlay;
			if(!TryUtilityLayout(CalcPrimaryButtonsWidth(false)))
			{
				UseCompactUtilityButtons = true;
				UseSecondaryUtilityButtonBar = true;
			}
		}
	}

	const bool HasSecondaryButtonBar = g_Config.m_ClTouchControls || UseSecondaryUtilityButtonBar;
	const bool ReplayOnOwnRow = UseSeparateReplayButtonBar || (g_Config.m_ClTouchControls && PrimaryButtonBarWidth < CalcPrimaryButtonsWidth(ShowDDRaceButtons) + UtilityButtonWidthNormal + UtilityButtonSpacingNormal + ViewReplayButtonWidthNormal);
	MainView.HSplitTop(45.0f + (HasSecondaryButtonBar ? 35.0f : 0.0f) + (ReplayOnOwnRow ? 35.0f : 0.0f), &ButtonBars, &MainView);
	const int ButtonBarsCorners = IGraphics::CORNER_ALL;
	AddMenuHitRegion(ButtonBars);
	ButtonBars.Draw(ms_ColorTabbarActive, ButtonBarsCorners, 10.0f);
	ButtonBars.Margin(10.0f, &ButtonBars);
	ButtonBars.HSplitTop(MenuButtonHeight, &ButtonBar, &ButtonBars);
	if(HasSecondaryButtonBar)
	{
		ButtonBars.HSplitTop(10.0f, nullptr, &ButtonBars);
		ButtonBars.HSplitTop(MenuButtonHeight, &ButtonBar2, &ButtonBars);
	}
	if(ReplayOnOwnRow)
	{
		ButtonBars.HSplitTop(10.0f, nullptr, &ButtonBars);
		ButtonBars.HSplitTop(MenuButtonHeight, &ReplayButtonBar, &ButtonBars);
	}

	CPerfTimer ButtonColumnTimer;
	char aButtonColumnPerfExtra[160];
	str_format(aButtonColumnPerfExtra, sizeof(aButtonColumnPerfExtra), "operation=ingame_esc_open context=online page=game tab=none frame=%" PRIu64, Client()->PerfFrame());
	bool ButtonColumnPerfLogged = false;
	auto LogButtonColumnPerf = [&]() {
		if(ButtonColumnPerfLogged)
			return;
		LogIngamePerfStage(Client(), "ingame_esc_button_column", ButtonColumnTimer.ElapsedMs(), false, aButtonColumnPerfExtra);
		ButtonColumnPerfLogged = true;
	};

	CUIRect UtilityButtonBar = UseSecondaryUtilityButtonBar ? ButtonBar2 : ButtonBar;
	const float UtilityButtonSpacing = UseCompactUtilityButtons ? UtilityButtonSpacingCompact : UtilityButtonSpacingNormal;
	const float DisconnectButtonWidth = UseCompactUtilityButtons ? DisconnectButtonWidthCompact : DisconnectButtonWidthNormal;
	const float DummyButtonWidth = UseCompactUtilityButtons ? DummyButtonWidthCompact : DummyButtonWidthNormal;
	const float EditHudButtonWidth = UseCompactUtilityButtons ? EditHudButtonWidthCompact : EditHudButtonWidthNormal;
	const float DemoButtonWidth = UseCompactUtilityButtons ? DemoButtonWidthCompact : DemoButtonWidthNormal;
	const float SaveReplayButtonWidth = UseCompactUtilityButtons ? SaveReplayButtonWidthCompact : SaveReplayButtonWidthNormal;
	const float DemoMarkerButtonWidth = UseCompactUtilityButtons ? DemoMarkerButtonWidthCompact : DemoMarkerButtonWidthNormal;

	// QmClient: 分段计时，定位首次打开 ESC 时按钮列 17ms 尖峰的来源
	CPerfTimer UtilityButtonsTimer;
	UtilityButtonBar.VSplitRight(DisconnectButtonWidth, &UtilityButtonBar, &Button);
	static CButtonContainer s_DisconnectButton;
	if(DoIngameMenuButton(PAGE_GAME, "ingame-game-disconnect", &s_DisconnectButton, pDisconnectButtonLabel, 0, &Button))
	{
		if((GameClient()->CurrentRaceTime() / 60 >= g_Config.m_ClConfirmDisconnectTime && g_Config.m_ClConfirmDisconnectTime >= 0) ||
			GameClient()->m_TouchControls.HasEditingChanges() ||
			GameClient()->m_Menus.m_MenusIngameTouchControls.UnsavedChanges())
		{
			char aBuf[256] = {'\0'};
			if(GameClient()->CurrentRaceTime() / 60 >= g_Config.m_ClConfirmDisconnectTime && g_Config.m_ClConfirmDisconnectTime >= 0)
			{
				str_copy(aBuf, Localize("Are you sure that you want to disconnect?"));
			}
			if(GameClient()->m_TouchControls.HasEditingChanges() ||
				GameClient()->m_Menus.m_MenusIngameTouchControls.UnsavedChanges())
			{
				if(aBuf[0] != '\0')
				{
					str_append(aBuf, "\n\n");
				}
				str_append(aBuf, Localize("There are unsaved changes in the touch controls editor. Saving first is recommended."));
			}
			// 断开确认沿用客户端面板主题，保留触摸控件未保存提示。
			s_DisconnectConfirm.Reset();
			s_DisconnectConfirm.DefaultButtons();
			str_copy(s_DisconnectConfirm.m_aTitle, pDisconnectButtonLabel);
			str_copy(s_DisconnectConfirm.m_aPositiveButtonLabel, pDisconnectButtonLabel);
			s_DisconnectConfirm.m_Tone = CUi::SConfirmPopupContext::ETone::DANGER;
			str_copy(s_DisconnectConfirm.m_aMessage, aBuf, sizeof(s_DisconnectConfirm.m_aMessage));
			Ui()->ShowPopupConfirm(Ui()->MouseX(), Ui()->MouseY(), &s_DisconnectConfirm);
			s_DisconnectPending = true;
		}
		else
		{
			Client()->Disconnect();
			RefreshBrowserTab(true);
			LogButtonColumnPerf();
			return;
		}
	}

	if(!SpectatorOnly)
	{
		UtilityButtonBar.VSplitRight(UtilityButtonSpacing, &UtilityButtonBar, nullptr);
		UtilityButtonBar.VSplitRight(DummyButtonWidth, &UtilityButtonBar, &Button);

		static CButtonContainer s_DummyButton;
		if(!Client()->DummyAllowed())
		{
			DoIngameMenuButton(PAGE_GAME, pDummyButtonTextId, &s_DummyButton, pDummyButtonLabel, 1, &Button);
			GameClient()->m_Tooltips.DoToolTip(&s_DummyButton, &Button, Localize("Dummies are not allowed on this server"));
		}
		else if(Client()->DummyConnectingDelayed())
		{
			DoIngameMenuButton(PAGE_GAME, pDummyButtonTextId, &s_DummyButton, pDummyButtonLabel, 1, &Button);
			GameClient()->m_Tooltips.DoToolTip(&s_DummyButton, &Button, Localize("Please wait…"));
		}
		else if(Client()->DummyConnecting())
		{
			DoIngameMenuButton(PAGE_GAME, pDummyButtonTextId, &s_DummyButton, pDummyButtonLabel, 1, &Button);
		}
		else if(DoIngameMenuButton(PAGE_GAME, pDummyButtonTextId, &s_DummyButton, pDummyButtonLabel, 0, &Button))
		{
			if(!Client()->DummyConnected())
			{
				GameClient()->m_QmAxiomAutoLogin.EnableDummyReconnectForServer();
				Client()->DummyConnect();
			}
			else
			{
				if(GameClient()->CurrentRaceTime() / 60 >= g_Config.m_ClConfirmDisconnectTime && g_Config.m_ClConfirmDisconnectTime >= 0)
				{
					// 断开分身同样是断线操作：Cancel/OK + 危险色。
					s_DisconnectDummyConfirm.Reset();
					s_DisconnectDummyConfirm.DefaultButtons();
					s_DisconnectDummyConfirm.m_Tone = CUi::SConfirmPopupContext::ETone::DANGER;
					str_copy(s_DisconnectDummyConfirm.m_aMessage, Localize("Are you sure that you want to disconnect your dummy?"), sizeof(s_DisconnectDummyConfirm.m_aMessage));
					Ui()->ShowPopupConfirm(Ui()->MouseX(), Ui()->MouseY(), &s_DisconnectDummyConfirm);
					s_DisconnectDummyPending = true;
				}
				else
				{
					GameClient()->OnDummyManualDisconnect();
					Client()->DummyDisconnect(nullptr);
					SetActive(false);
				}
			}
		}
	}

	UtilityButtonBar.VSplitRight(UtilityButtonSpacing, &UtilityButtonBar, nullptr);
	UtilityButtonBar.VSplitRight(EditHudButtonWidth, &UtilityButtonBar, &Button);
	static CButtonContainer s_EditHudButton;
	if(DoIngameMenuButton(PAGE_GAME, "ingame-game-edit-hud", &s_EditHudButton, pEditHudButtonLabel, 0, &Button))
	{
		GameClient()->m_HudEditor.SetActive(true);
		SetActive(false);
	}

	UtilityButtonBar.VSplitRight(UtilityButtonSpacing, &UtilityButtonBar, nullptr);
	UtilityButtonBar.VSplitRight(DemoButtonWidth, &UtilityButtonBar, &Button);
	static CButtonContainer s_DemoButton;
	if(DoIngameMenuButton(PAGE_GAME, pDemoButtonTextId, &s_DemoButton, pDemoButtonLabel, 0, &Button))
	{
		if(!Recording)
			Client()->DemoRecorder_Start(Client()->GetCurrentMap(), true, RECORDER_MANUAL);
		else
			Client()->DemoRecorder(RECORDER_MANUAL)->Stop(IDemoRecorder::EStopMode::KEEP_FILE);
	}

	if(!ReplayOnOwnRow)
		UtilityButtonBar.VSplitRight(UtilityButtonSpacing, &UtilityButtonBar, nullptr);
	CUIRect &ReplayButtons = ReplayOnOwnRow ? ReplayButtonBar : UtilityButtonBar;
	const float ViewReplayButtonWidth = UseCompactUtilityButtons ? ViewReplayButtonWidthCompact : ViewReplayButtonWidthNormal;
	ReplayButtons.VSplitRight(std::clamp(ViewReplayButtonWidth, 0.0f, std::max(0.0f, ReplayButtons.w)), &ReplayButtons, &Button);
	static CButtonContainer s_ViewReplayButton;
	if(DoIngameMenuButton(PAGE_GAME, ViewingReplay ? "ingame-game-replay-exit" : "ingame-game-replay-view", &s_ViewReplayButton, pViewReplayLabel, 0, &Button,
		   BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::BASE, ReplayViewer.IsBusy()))
	{
		if(ViewingReplay)
		{
			ReplayViewer.ViewStop();
			SetActive(false);
		}
		else
		{
			// 手动录制优先，其次使用当前地图的自动录制或短时回放缓冲。
			for(int Recorder : {RECORDER_MANUAL, RECORDER_AUTO, RECORDER_REPLAYS, RECORDER_RACE})
			{
				const IDemoRecorder *pRecorder = DemoRecorder(Recorder);
				if(pRecorder->IsRecording() && pRecorder->Length() >= 1)
				{
					ReplayViewer.ImportDemo(pRecorder->CurrentFilename(), IStorage::TYPE_SAVE_OR_ABSOLUTE);
					return;
				}
			}
			SetDemoBrowserSource(DEMO_BROWSER_SOURCE_DEMOS);
			SetGamePage(PAGE_DEMOS);
		}
		return;
	}

	if(ShowSaveReplayButton)
	{
		UtilityButtonBar.VSplitRight(UtilityButtonSpacing, &UtilityButtonBar, nullptr);
		UtilityButtonBar.VSplitRight(SaveReplayButtonWidth, &UtilityButtonBar, &Button);
		static CButtonContainer s_SaveReplayButton;
		if(DoIngameMenuButton(PAGE_GAME, "ingame-game-save-replay", &s_SaveReplayButton, aSaveReplayButtonLabel, 0, &Button))
		{
			Client()->SaveReplay(g_Config.m_ClEscReplayLengthMinutes * 60);
		}
	}

	UtilityButtonBar.VSplitRight(UtilityButtonSpacing, &UtilityButtonBar, nullptr);
	UtilityButtonBar.VSplitRight(DemoMarkerButtonWidth, &UtilityButtonBar, &Button);
	static CButtonContainer s_DemoMarkerButton;
	if(DoIngameMenuButton(PAGE_GAME, "ingame-game-mark-demo", &s_DemoMarkerButton, pDemoMarkerButtonLabel, 0, &Button))
	{
		const EDemoMarkerResult DemoMarkerResult = Client()->AddDemoMarker();
		if(DemoMarkerResult == EDemoMarkerResult::ADDED)
			GameClient()->Echo(Localize("Demo marker added"));
		else
			GameClient()->Echo(Localize("No demo is being recorded"));
	}

	LogIngamePerfStage(Client(), "ingame_esc_buttons_utility", UtilityButtonsTimer.ElapsedMs(), false, aButtonColumnPerfExtra);
	CPerfTimer PrimaryButtonsTimer;

	if(!SpectatorOnly && GameClient()->m_Snap.m_pLocalInfo && GameClient()->m_Snap.m_pGameInfoObj && !Paused && !Spec)
	{
		if(ShowSpectateButton)
		{
			ButtonBar.VSplitLeft(SpectateButtonWidth, &Button, &ButtonBar);
			ButtonBar.VSplitLeft(5.0f, nullptr, &ButtonBar);
			static CButtonContainer s_SpectateButton;
			if(!Client()->DummyConnecting() && DoIngameMenuButton(PAGE_GAME, "ingame-game-spectate", &s_SpectateButton, pSpectateButtonLabel, 0, &Button))
			{
				if(g_Config.m_ClDummy == 0 || Client()->DummyConnected())
				{
					GameClient()->SendSwitchTeam(TEAM_SPECTATORS);
					SetActive(false);
				}
			}
		}

		if(GameClient()->IsTeamPlay())
		{
			if(GameClient()->m_Snap.m_pLocalInfo->m_Team != TEAM_RED)
			{
				ButtonBar.VSplitLeft(JoinRedButtonWidth, &Button, &ButtonBar);
				ButtonBar.VSplitLeft(5.0f, nullptr, &ButtonBar);
				static CButtonContainer s_JoinRedButton;
				if(!Client()->DummyConnecting() && DoIngameMenuButton(PAGE_GAME, "ingame-game-join-red", &s_JoinRedButton, pJoinRedButtonLabel, 0, &Button))
				{
					GameClient()->SendSwitchTeam(TEAM_RED);
					SetActive(false);
				}
			}

			if(GameClient()->m_Snap.m_pLocalInfo->m_Team != TEAM_BLUE)
			{
				ButtonBar.VSplitLeft(JoinBlueButtonWidth, &Button, &ButtonBar);
				ButtonBar.VSplitLeft(5.0f, nullptr, &ButtonBar);
				static CButtonContainer s_JoinBlueButton;
				if(!Client()->DummyConnecting() && DoIngameMenuButton(PAGE_GAME, "ingame-game-join-blue", &s_JoinBlueButton, pJoinBlueButtonLabel, 0, &Button))
				{
					GameClient()->SendSwitchTeam(TEAM_BLUE);
					SetActive(false);
				}
			}
		}
		else
		{
			if(GameClient()->m_Snap.m_pLocalInfo->m_Team != TEAM_GAME)
			{
				ButtonBar.VSplitLeft(JoinGameButtonWidth, &Button, &ButtonBar);
				ButtonBar.VSplitLeft(5.0f, nullptr, &ButtonBar);
				static CButtonContainer s_JoinGameButton;
				if(!Client()->DummyConnecting() && DoIngameMenuButton(PAGE_GAME, "ingame-game-join-game", &s_JoinGameButton, pJoinGameButtonLabel, 0, &Button))
				{
					GameClient()->SendSwitchTeam(TEAM_GAME);
					SetActive(false);
				}
			}
		}

		if(GameClient()->m_Snap.m_pLocalInfo->m_Team != TEAM_SPECTATORS && (ShowDDRaceButtons || !GameClient()->IsTeamPlay()))
		{
			ButtonBar.VSplitLeft(KillButtonWidth, &Button, &ButtonBar);
			ButtonBar.VSplitLeft(5.0f, nullptr, &ButtonBar);

			static CButtonContainer s_KillButton;
			if(DoIngameMenuButton(PAGE_GAME, "ingame-game-kill", &s_KillButton, pKillButtonLabel, 0, &Button))
			{
				GameClient()->SendKill();
				SetActive(false);
			}
		}
	}

	if(!SpectatorOnly && GameClient()->m_ReceivedDDNetPlayer && GameClient()->m_Snap.m_pLocalInfo && (ShowDDRaceButtons || !GameClient()->IsTeamPlay()))
	{
		if(GameClient()->m_Snap.m_pLocalInfo->m_Team != TEAM_SPECTATORS || Paused || Spec)
		{
			ButtonBar.VSplitLeft(CurrentPauseButtonWidth, &Button, &ButtonBar);
			ButtonBar.VSplitLeft(5.0f, nullptr, &ButtonBar);

			static CButtonContainer s_PauseButton;
			if(DoIngameMenuButton(PAGE_GAME, pPauseButtonTextId, &s_PauseButton, pPauseButtonLabel, 0, &Button))
			{
				Console()->ExecuteLine("say /pause", IConsole::CLIENT_ID_UNSPECIFIED);
				SetActive(false);
			}
		}

		if(GameClient()->m_Snap.m_pLocalInfo->m_Team != TEAM_SPECTATORS && !Paused && !Spec)
		{
			const float ReservedWidth = ShowAutoCameraButton ? (AutoCameraButtonWidth + PrimaryButtonSpacing) : 0.0f;

			const bool CompactPractice = ButtonBar.w < NormalPracticeButtonWidth + PrimaryButtonSpacing + ReservedWidth;
			float PracticeButtonWidth = CompactPractice ? CompactPracticeButtonWidth : NormalPracticeButtonWidth;
			const float MaxPracticeButtonWidth = std::max(0.0f, ButtonBar.w - ReservedWidth);
			if(MaxPracticeButtonWidth < PracticeButtonMinWidth)
				PracticeButtonWidth = MaxPracticeButtonWidth;
			else
				PracticeButtonWidth = std::clamp(PracticeButtonWidth, PracticeButtonMinWidth, MaxPracticeButtonWidth);

			if(PracticeButtonWidth > 0.0f)
			{
				ButtonBar.VSplitLeft(PracticeButtonWidth, &Button, &ButtonBar);
				if(ButtonBar.w >= PrimaryButtonSpacing)
					ButtonBar.VSplitLeft(PrimaryButtonSpacing, nullptr, &ButtonBar);

				static CButtonContainer s_FastPracticeButton;
				const bool UseCompactLabel = CompactPractice || PracticeButtonWidth <= CompactPracticeButtonWidth;
				const char *pFastPracticeButtonLabel = UseCompactLabel ? "fp" : pFastPracticeLabel;
				const char *pFastPracticeButtonTextId = UseCompactLabel ? "ingame-game-fast-practice-compact" : pFastPracticeTextId;
				if(DoIngameMenuButton(PAGE_GAME, pFastPracticeButtonTextId, &s_FastPracticeButton, pFastPracticeButtonLabel, FastPracticeEnabled ? 1 : 0, &Button))
				{
					SetActive(false);
					GameClient()->m_FastPractice.Toggle(true);
					LogButtonColumnPerf();
					return;
				}
			}
		}
	}

	if(GameClient()->m_Snap.m_pLocalInfo && (GameClient()->m_Snap.m_pLocalInfo->m_Team == TEAM_SPECTATORS || Paused || Spec))
	{
		ButtonBar.VSplitLeft(32.0f, &Button, &ButtonBar);
		ButtonBar.VSplitLeft(5.0f, nullptr, &ButtonBar);

		static CButtonContainer s_AutoCameraButton;

		bool Active = GameClient()->m_Camera.m_AutoSpecCamera && GameClient()->m_Camera.SpectatingPlayer() && GameClient()->m_Camera.CanUseAutoSpecCamera();
		bool Enabled = g_Config.m_ClSpecAutoSync;
		if(Ui()->DoButton_QmIcon(&s_AutoCameraButton, EQmIcon::CAMERA, FONT_ICON_CAMERA, !Active, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, Enabled))
		{
			GameClient()->m_Camera.ToggleAutoSpecCamera();
		}
		GameClient()->m_Camera.UpdateAutoSpecCameraTooltip();
		GameClient()->m_Tooltips.DoToolTip(&s_AutoCameraButton, &Button, GameClient()->m_Camera.AutoSpecCameraTooltip());
	}

	if(g_Config.m_ClTouchControls)
	{
		ButtonBar2.VSplitLeft(200.0f, &Button, &ButtonBar2);
		static CButtonContainer s_TouchControlsEditButton;
		// 这是进入触控编辑器的动作，不是开关状态：用按钮，编辑中时只做选中高亮。
		if(DoIngameMenuButton(PAGE_GAME, "ingame-game-edit-touch-controls", &s_TouchControlsEditButton, Localize("Edit touch controls"), GameClient()->m_TouchControls.IsEditingActive() ? 1 : 0, &Button))
		{
			if(GameClient()->m_TouchControls.IsEditingActive() && m_MenusIngameTouchControls.UnsavedChanges())
			{
				m_MenusIngameTouchControls.m_pOldSelectedButton = GameClient()->m_TouchControls.SelectedButton();
				m_MenusIngameTouchControls.m_pNewSelectedButton = nullptr;
				// 这里不是破坏性操作但会丢未保存的编辑：保留 Save / Cancel 两个动词。
				s_TurnOffEditorConfirm.Reset();
				str_copy(s_TurnOffEditorConfirm.m_aPositiveButtonLabel, Localize("Save"), sizeof(s_TurnOffEditorConfirm.m_aPositiveButtonLabel));
				str_copy(s_TurnOffEditorConfirm.m_aNegativeButtonLabel, Localize("Cancel"), sizeof(s_TurnOffEditorConfirm.m_aNegativeButtonLabel));
				str_copy(s_TurnOffEditorConfirm.m_aMessage, Localize("Save all changes before turning off the editor?"), sizeof(s_TurnOffEditorConfirm.m_aMessage));
				Ui()->ShowPopupConfirm(Ui()->MouseX(), Ui()->MouseY(), &s_TurnOffEditorConfirm);
				s_TurnOffEditorPending = true;
			}
			else
			{
				GameClient()->m_TouchControls.SetEditingActive(!GameClient()->m_TouchControls.IsEditingActive());
				if(GameClient()->m_TouchControls.IsEditingActive())
				{
					GameClient()->m_TouchControls.ResetVirtualVisibilities();
					m_MenusIngameTouchControls.m_EditElement = CMenusIngameTouchControls::EElementType::LAYOUT;
				}
				else
				{
					m_MenusIngameTouchControls.ResetButtonPointers();
				}
			}
		}

		ButtonBar2.VSplitRight(80.0f, &ButtonBar2, &Button);
		static CButtonContainer s_CloseButton;
		if(DoIngameMenuButton(PAGE_GAME, "ingame-game-close", &s_CloseButton, Localize("Close"), 0, &Button))
		{
			SetActive(false);
		}

		ButtonBar2.VSplitRight(5.0f, &ButtonBar2, nullptr);
		ButtonBar2.VSplitRight(160.0f, &ButtonBar2, &Button);
		static CButtonContainer s_RemoveConsoleButton;
		if(DoIngameMenuButton(PAGE_GAME, "ingame-game-remote-console", &s_RemoveConsoleButton, Localize("Remote console"), 0, &Button))
		{
			Console()->ExecuteLine("toggle_remote_console", IConsole::CLIENT_ID_UNSPECIFIED);
		}

		ButtonBar2.VSplitRight(5.0f, &ButtonBar2, nullptr);
		ButtonBar2.VSplitRight(120.0f, &ButtonBar2, &Button);
		static CButtonContainer s_LocalConsoleButton;
		if(DoIngameMenuButton(PAGE_GAME, "ingame-game-console", &s_LocalConsoleButton, Localize("Console"), 0, &Button))
		{
			Console()->ExecuteLine("toggle_local_console", IConsole::CLIENT_ID_UNSPECIFIED);
		}
		// Only when these are all false, the preview page is rendered. Once the page is not rendered, update is needed upon next rendering.
		if(!GameClient()->m_TouchControls.IsEditingActive() || m_MenusIngameTouchControls.m_CurrentMenu != CMenusIngameTouchControls::EMenuType::MENU_BUTTONS || GameClient()->m_TouchControls.IsButtonEditing())
			m_MenusIngameTouchControls.m_NeedUpdatePreview = true;
		// Quit preview all buttons automatically.
		if(!GameClient()->m_TouchControls.IsEditingActive() || m_MenusIngameTouchControls.m_CurrentMenu != CMenusIngameTouchControls::EMenuType::MENU_PREVIEW)
			GameClient()->m_TouchControls.SetPreviewAllButtons(false);
	}
	LogIngamePerfStage(Client(), "ingame_esc_buttons_primary", PrimaryButtonsTimer.ElapsedMs(), false, aButtonColumnPerfExtra);
	LogButtonColumnPerf();
	if(GameClient()->m_TouchControls.IsEditingActive())
	{
		// 先处理上一帧确认窗的结果：DoPopupType 每帧都会重复请求同一个弹窗，
		// 结果必须在这里落地，否则编辑器状态机永远停在同一个请求上。
		m_MenusIngameTouchControls.PollConfirm();
		// Resolve issues if needed before rendering, so the elements could have a correct value on this frame.
		// Issues need to be resolved before popup. So CheckCachedSettings could not be bad.
		m_MenusIngameTouchControls.ResolveIssues();
		// Do Popups if needed.
		CTouchControls::CPopupParam PopupParam = GameClient()->m_TouchControls.RequiredPopup();
		if(PopupParam.m_PopupType != CTouchControls::EPopupType::NUM_POPUPS)
		{
			m_MenusIngameTouchControls.DoPopupType(PopupParam);
			return;
		}
		if(m_MenusIngameTouchControls.m_FirstEnter)
		{
			m_MenusIngameTouchControls.m_aCachedVisibilities[(int)CTouchControls::EButtonVisibility::DEMO_PLAYER] = CMenusIngameTouchControls::EVisibilityType::EXCLUDE;
			m_MenusIngameTouchControls.m_ColorActive = color_cast<ColorHSLA>(GameClient()->m_TouchControls.BackgroundColorActive()).Pack(true);
			m_MenusIngameTouchControls.m_ColorInactive = color_cast<ColorHSLA>(GameClient()->m_TouchControls.BackgroundColorInactive()).Pack(true);
			m_MenusIngameTouchControls.m_FirstEnter = false;
		}
		// Their width is all 505.0f, height is adjustable, you can directly change its h value, so no need for changing where tab is.
		CUIRect SelectingTab;
		MainView.HSplitTop(40.0f, nullptr, &MainView);
		MainView.VMargin((MainView.w - CMenusIngameTouchControls::BUTTON_EDITOR_WIDTH) / 2.0f, &MainView);
		MainView.HSplitTop(25.0f, &SelectingTab, &MainView);

		static bool s_TouchMenuTransitionInitialized = false;
		static CMenusIngameTouchControls::EMenuType s_PrevTouchMenu = CMenusIngameTouchControls::EMenuType::MENU_FILE;
		static float s_TouchMenuTransitionDirection = 0.0f;
		const uint64_t TouchMenuSwitchNode = UiAnimNodeKey("ingame_touch_menu_switch");

		m_MenusIngameTouchControls.RenderSelectingTab(SelectingTab);
		if(!s_TouchMenuTransitionInitialized)
		{
			s_PrevTouchMenu = m_MenusIngameTouchControls.m_CurrentMenu;
			s_TouchMenuTransitionInitialized = true;
		}
		else if(m_MenusIngameTouchControls.m_CurrentMenu != s_PrevTouchMenu)
		{
			s_TouchMenuTransitionDirection = static_cast<int>(m_MenusIngameTouchControls.m_CurrentMenu) > static_cast<int>(s_PrevTouchMenu) ? 1.0f : -1.0f;
			TriggerUiSwitchAnimation(TouchMenuSwitchNode, 0.18f);
			s_PrevTouchMenu = m_MenusIngameTouchControls.m_CurrentMenu;
		}

		const float TransitionStrength = ReadUiSwitchAnimation(TouchMenuSwitchNode);
		const bool TransitionActive = TransitionStrength > 0.0f && s_TouchMenuTransitionDirection != 0.0f;
		const float TransitionAlpha = UiSwitchAnimationAlpha(TransitionStrength);
		CUIRect MenuContent = MainView;
		const CUIRect MenuContentClip = MainView;
		// 过渡趟只绘制：命中与按钮状态必须在目标矩形上结算。
		CUiScopedPointerInputSuppression ContentInputSuppression(Ui(), TransitionActive);
		if(TransitionActive)
		{
			Ui()->ClipEnable(&MenuContentClip);
			ApplyUiSwitchOffset(MenuContent, TransitionStrength, s_TouchMenuTransitionDirection, false, 0.08f, 24.0f, 120.0f);
		}

		switch(m_MenusIngameTouchControls.m_CurrentMenu)
		{
		case CMenusIngameTouchControls::EMenuType::MENU_FILE: m_MenusIngameTouchControls.RenderTouchControlsEditor(MenuContent); break;
		case CMenusIngameTouchControls::EMenuType::MENU_BUTTONS: m_MenusIngameTouchControls.RenderTouchButtonEditor(MenuContent); break;
		case CMenusIngameTouchControls::EMenuType::MENU_SETTINGS: m_MenusIngameTouchControls.RenderConfigSettings(MenuContent); break;
		case CMenusIngameTouchControls::EMenuType::MENU_PREVIEW: m_MenusIngameTouchControls.RenderPreviewSettings(MenuContent); break;
		default: dbg_assert_failed("Unknown selected tab value = %d.", (int)m_MenusIngameTouchControls.m_CurrentMenu);
		}
		if(TransitionActive)
		{
			if(TransitionAlpha > 0.0f)
				DrawUiSwitchTransitionOverlay(MenuContentClip, ColorRGBA(0.0f, 0.0f, 0.0f, TransitionAlpha));
			Ui()->ClipDisable();
		}
	}
}

void CMenus::PopupConfirmDisconnect()
{
	Client()->Disconnect();
	Ui()->SetActiveItem(nullptr);
	RefreshBrowserTab(true);
}

void CMenus::PopupConfirmDisconnectDummy()
{
	GameClient()->OnDummyManualDisconnect();
	Client()->DummyDisconnect(nullptr);
	SetActive(false);
}

void CMenus::PopupConfirmDiscardTouchControlsChanges()
{
	if(GameClient()->m_TouchControls.LoadConfigurationFromFile(IStorage::TYPE_ALL))
	{
		m_MenusIngameTouchControls.m_ColorActive = color_cast<ColorHSLA>(GameClient()->m_TouchControls.BackgroundColorActive()).Pack(true);
		m_MenusIngameTouchControls.m_ColorInactive = color_cast<ColorHSLA>(GameClient()->m_TouchControls.BackgroundColorInactive()).Pack(true);
		GameClient()->m_TouchControls.SetEditingChanges(false);
	}
	else
	{
		SWarning Warning(Localize("Error loading touch controls"), Localize("Could not load touch controls from file. See local console for details."));
		Warning.m_AutoHide = false;
		Client()->AddWarning(Warning);
	}
}

void CMenus::PopupConfirmResetTouchControls()
{
	bool Success = false;
	for(int StorageType = IStorage::TYPE_SAVE + 1; StorageType < Storage()->NumPaths(); ++StorageType)
	{
		if(GameClient()->m_TouchControls.LoadConfigurationFromFile(StorageType))
		{
			Success = true;
			break;
		}
	}
	if(Success)
	{
		m_MenusIngameTouchControls.m_ColorActive = color_cast<ColorHSLA>(GameClient()->m_TouchControls.BackgroundColorActive()).Pack(true);
		m_MenusIngameTouchControls.m_ColorInactive = color_cast<ColorHSLA>(GameClient()->m_TouchControls.BackgroundColorInactive()).Pack(true);
		GameClient()->m_TouchControls.SetEditingChanges(true);
	}
	else
	{
		SWarning Warning(Localize("Error loading touch controls"), Localize("Could not load default touch controls from file. See local console for details."));
		Warning.m_AutoHide = false;
		Client()->AddWarning(Warning);
	}
}

void CMenus::PopupConfirmImportTouchControlsClipboard()
{
	if(GameClient()->m_TouchControls.LoadConfigurationFromClipboard())
	{
		m_MenusIngameTouchControls.m_ColorActive = color_cast<ColorHSLA>(GameClient()->m_TouchControls.BackgroundColorActive()).Pack(true);
		m_MenusIngameTouchControls.m_ColorInactive = color_cast<ColorHSLA>(GameClient()->m_TouchControls.BackgroundColorInactive()).Pack(true);
		GameClient()->m_TouchControls.SetEditingChanges(true);
	}
	else
	{
		SWarning Warning(Localize("Error loading touch controls"), Localize("Could not load touch controls from clipboard. See local console for details."));
		Warning.m_AutoHide = false;
		Client()->AddWarning(Warning);
	}
}

void CMenus::PopupConfirmDeleteButton()
{
	GameClient()->m_TouchControls.DeleteSelectedButton();
	m_MenusIngameTouchControls.ResetCachedSettings();
	GameClient()->m_TouchControls.SetEditingChanges(true);
}

void CMenus::PopupCancelDeselectButton()
{
	m_MenusIngameTouchControls.ResetButtonPointers();
	m_MenusIngameTouchControls.SetUnsavedChanges(false);
	m_MenusIngameTouchControls.ResetCachedSettings();
}

void CMenus::PopupConfirmSelectedNotVisible()
{
	if(m_MenusIngameTouchControls.UnsavedChanges())
	{
		// The m_pSelectedButton can't nullptr, because this function is triggered when selected button not visible.
		m_MenusIngameTouchControls.m_pOldSelectedButton = GameClient()->m_TouchControls.SelectedButton();
		m_MenusIngameTouchControls.m_pNewSelectedButton = nullptr;
		m_MenusIngameTouchControls.m_CloseMenu = true;
		m_MenusIngameTouchControls.ChangeSelectedButtonWhileHavingUnsavedChanges();
	}
	else
	{
		m_MenusIngameTouchControls.ResetButtonPointers();
		GameClient()->m_Menus.SetActive(false);
	}
}

void CMenus::PopupConfirmChangeSelectedButton()
{
	if(m_MenusIngameTouchControls.CheckCachedSettings())
	{
		GameClient()->m_TouchControls.SetSelectedButton(m_MenusIngameTouchControls.m_pNewSelectedButton);
		m_MenusIngameTouchControls.SaveCachedSettingsToTarget(m_MenusIngameTouchControls.m_pOldSelectedButton);
		// Update wild pointer.
		if(m_MenusIngameTouchControls.m_pNewSelectedButton != nullptr)
			m_MenusIngameTouchControls.m_pNewSelectedButton = GameClient()->m_TouchControls.SelectedButton();
		GameClient()->m_TouchControls.SetEditingChanges(true);
		m_MenusIngameTouchControls.SetUnsavedChanges(false);
		PopupCancelChangeSelectedButton();
	}
}

void CMenus::PopupCancelChangeSelectedButton()
{
	GameClient()->m_TouchControls.SetSelectedButton(m_MenusIngameTouchControls.m_pNewSelectedButton);
	m_MenusIngameTouchControls.CacheAllSettingsFromTarget(m_MenusIngameTouchControls.m_pNewSelectedButton);
	m_MenusIngameTouchControls.SetUnsavedChanges(false);
	if(m_MenusIngameTouchControls.m_pNewSelectedButton != nullptr)
	{
		m_MenusIngameTouchControls.UpdateSampleButton();
	}
	else
	{
		m_MenusIngameTouchControls.ResetButtonPointers();
	}
	if(m_MenusIngameTouchControls.m_CloseMenu)
		GameClient()->m_Menus.SetActive(false);
}

void CMenus::PopupConfirmTurnOffEditor()
{
	if(m_MenusIngameTouchControls.CheckCachedSettings())
	{
		m_MenusIngameTouchControls.SaveCachedSettingsToTarget(m_MenusIngameTouchControls.m_pOldSelectedButton);
		GameClient()->m_TouchControls.SetEditingActive(!GameClient()->m_TouchControls.IsEditingActive());
		m_MenusIngameTouchControls.ResetButtonPointers();
	}
}

void CMenus::PopupConfirmOpenWiki() const
{
	Client()->ViewLink(Localize("https://wiki.ddnet.org/wiki/Touch_controls"));
}

void CMenus::RenderIngameServerInfoValueCached(const char *pTextId, unsigned &TextHash, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps)
{
	const char *pSafeText = pText != nullptr ? pText : "";
	if(m_MenuTextPlanCollecting)
	{
		const SMenuTextStyleKey StyleKey = BuildMenuTextStyleKey(pRect, Size, Align, LabelProps);
		CollectMenuTextPlanItem(MENU_TEXT_SCOPE_INGAME, PAGE_SERVER_INFO, -1, -1, pTextId, pSafeText, pRect, Size, Align, LabelProps, StyleKey);
		return;
	}

	TextHash = str_quickhash(pSafeText);
	CUIElement *pReadyElement = nullptr;
	if(RequestSnapshotTextContainer(pTextId, pRect, pSafeText, Size, Align, LabelProps, &pReadyElement) && pReadyElement != nullptr)
	{
		RenderSnapshotTextContainer(*pReadyElement, pRect);
	}
	else
	{
		const auto LastReady = m_SnapshotTextLastReadyByScope.find(pTextId != nullptr ? pTextId : "");
		if(LastReady != m_SnapshotTextLastReadyByScope.end())
			RenderSnapshotTextContainer(*LastReady->second, pRect);
	}
}

void CMenus::RenderSnapshotTextContainer(CUIElement &Element, const CUIRect *pRect) const
{
	if(pRect == nullptr)
		return;
	const CUIElement::SUIElementRect *pElementRect = Element.Rect(0);
	if(pElementRect == nullptr || !pElementRect->m_UITextContainer.Valid())
		return;
	// 与标签（DoMenuLabelStreamed）走**同一个**对齐渲染入口：标签按矩形垂直居中，
	// 数值以前是在矩形左上角直接出图，于是同一行里「游戏模式：」和它的值差半个字高。
	// 快照容器和标签容器本来就是同一种容器，对齐规则也必须同一条。
	// 烘色模型不变：容器自带逐字色段时底色由 TextContainerTint() 给出。
	Ui()->RenderLabelTextContainerAligned(*pElementRect, pRect, TEXTALIGN_ML);
}

bool CMenus::RequestSnapshotTextContainer(const char *pScope, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps, CUIElement **ppReadyElement)
{
	if(ppReadyElement != nullptr)
		*ppReadyElement = nullptr;
	if(pRect == nullptr || pText == nullptr)
		return false;
	SMenuSnapshotTextKey Key;
	Key.m_Scope = pScope != nullptr ? pScope : "";
	Key.m_TextHash = str_quickhash(pText);
	Key.m_Width = round_to_int(pRect->w * 10.0f);
	Key.m_FontSize = round_to_int(Size * 10.0f);
	Key.m_Align = Align;
	Key.m_LocaleHash = str_quickhash(g_Config.m_ClLanguagefile);
	Key.m_UiScaleHash = (uint64_t)round_to_int(Graphics()->ScreenHiDPIScale() * 1000.0f);
	auto It = m_SnapshotTextCache.find(Key);
	if(It == m_SnapshotTextCache.end())
	{
		// 延迟等值会不断变化，给缓存和排队请求设上限，同时保留每个字段的回退容器。
		constexpr size_t MaxSnapshotTextEntries = 128;
		if(m_SnapshotTextCache.size() >= MaxSnapshotTextEntries)
		{
			const auto Evict = std::find_if(m_SnapshotTextCache.begin(), m_SnapshotTextCache.end(), [this](const auto &Candidate) {
				const auto LastReady = m_SnapshotTextLastReadyByScope.find(Candidate.first.m_Scope);
				if(LastReady != m_SnapshotTextLastReadyByScope.end() && LastReady->second == &Candidate.second.m_Element)
					return false;
				return Candidate.second.m_Ready || std::find(m_SnapshotTextPending.begin(), m_SnapshotTextPending.end(), Candidate.first) == m_SnapshotTextPending.end();
			});
			if(Evict == m_SnapshotTextCache.end())
				return false;
			m_SnapshotTextCache.erase(Evict);
		}
		It = m_SnapshotTextCache.try_emplace(Key).first;
	}

	SMenuSnapshotTextEntry &Entry = It->second;
	if(Entry.m_Ready && Entry.m_Text == pText && Entry.m_Element.Rect(0)->m_UITextContainer.Valid())
	{
		Entry.m_pLastReadyElement = &Entry.m_Element;
		m_SnapshotTextLastReadyByScope[Key.m_Scope] = Entry.m_pLastReadyElement;
		if(ppReadyElement != nullptr)
			*ppReadyElement = Entry.m_pLastReadyElement;
		return true;
	}
	Entry.m_Ready = false;
	Entry.m_Text = pText;
	Entry.m_Rect = *pRect;
	Entry.m_Size = Size;
	Entry.m_Align = Align;
	Entry.m_LabelProps = LabelProps;
	if(std::find(m_SnapshotTextPending.begin(), m_SnapshotTextPending.end(), Key) == m_SnapshotTextPending.end())
		m_SnapshotTextPending.push_back(Key);
	return false;
}

void CMenus::DrainSnapshotTextContainers()
{
	if(m_SnapshotTextPending.empty())
		return;
	int SnapshotCacheMiss = 0;
	int TextContainerNew = 0;
	while(m_IngameTextFrameBudget.m_TextContainerTokens > 0 && !m_SnapshotTextPending.empty())
	{
		const SMenuSnapshotTextKey Key = m_SnapshotTextPending.front();
		m_SnapshotTextPending.erase(m_SnapshotTextPending.begin());
		auto It = m_SnapshotTextCache.find(Key);
		if(It == m_SnapshotTextCache.end())
			continue;
		++SnapshotCacheMiss;
		--m_IngameTextFrameBudget.m_TextContainerTokens;
		SMenuSnapshotTextEntry &Entry = It->second;
		if(!Entry.m_Element.IsRegistered() && !Entry.m_Element.TryInit(Ui(), 1))
			continue;
		bool TextContainerRecreated = false;
		Ui()->DoLabelStreamed(*Entry.m_Element.Rect(0), &Entry.m_Rect, Entry.m_Text.c_str(), Entry.m_Size, Entry.m_Align, Entry.m_LabelProps, -1, nullptr, false, &TextContainerRecreated);
		if(TextContainerRecreated)
			++TextContainerNew;
		Entry.m_Ready = Entry.m_Element.Rect(0)->m_UITextContainer.Valid();
		if(Entry.m_Ready)
		{
			Entry.m_pLastReadyElement = &Entry.m_Element;
			m_SnapshotTextLastReadyByScope[Key.m_Scope] = Entry.m_pLastReadyElement;
		}
	}
	if(QmPerfEnabled() && (SnapshotCacheMiss > 0 || TextContainerNew > 0))
	{
		char aPayload[192];
		str_format(aPayload, sizeof(aPayload), "event=text_runtime_budget page=game operation=ingame_server_info frame=%" PRIu64 " snapshot_cache_miss=%d text_container_new=%d text_container_uploads=%d text_container_create_ms=0.000 text_container_upload_ms=0.000",
			(uint64_t)Client()->PerfFrame(), SnapshotCacheMiss, TextContainerNew, TextContainerNew);
		QmPerfLogPayload("perf/text", aPayload, Client(), "game");
	}
}

void CMenus::PrepareIngameServerInfoTextRuntime(const CUIRect *pMainView)
{
	// QmClient: 细分计时定位 prepare 的 20ms 尖峰（plan 收集 vs 同步预建）
	CPerfTimer PrebuildTimer;
	PrebuildIngameEscTextPoolBeforeOpen(16);
	LogIngamePerfStage(Client(), "ingame_server_info_prebuild", PrebuildTimer.ElapsedMs(), false, nullptr);
	CUIRect MainView;
	if(pMainView != nullptr)
	{
		MainView = *pMainView;
	}
	else
	{
		CUIRect Screen = *Ui()->Screen();
		CUIRect TabBar;
		const float MenubarHeight = 24.0f;
		Screen.HSplitTop(MenubarHeight, &TabBar, &MainView);
		MainView.HSplitTop(6.0f, nullptr, &MainView);
	}

	const float MotdFontSize = ui_token::motd::FONT_SIZE;

	SSettingsAdaptiveBudgetInput TextBudgetInput;
	TextBudgetInput.m_FrameId = Client()->PerfFrame();
	str_copy(TextBudgetInput.m_aOperation, "ingame_server_info", sizeof(TextBudgetInput.m_aOperation));
	str_copy(TextBudgetInput.m_aPage, "game", sizeof(TextBudgetInput.m_aPage));
	str_copy(TextBudgetInput.m_aTab, "server_info", sizeof(TextBudgetInput.m_aTab));
	str_copy(TextBudgetInput.m_aContext, SettingsPerfContextName(), sizeof(TextBudgetInput.m_aContext));
	TextBudgetInput.m_FrameMsAverage = QmUiCpuMsAverage();
	TextBudgetInput.m_FrameMsP95 = QmUiCpuMsP95();
	TextBudgetInput.m_TargetFrameMs = QmUiTargetFrameMs();
	TextBudgetInput.m_BackgroundBacklog = std::max(1, (int)m_SnapshotTextPending.size() + 1);
	TextBudgetInput.m_VisibleWaiting = 1;
	PrepareSettingsAdaptiveBudgetInput(TextBudgetInput);
	m_IngameTextFrameBudget = GameClient()->FrameScheduler()->ComputeBudget(EFrameSchedulerConsumer::IngameServerInfo, TextBudgetInput);
	LogSettingsAdaptiveBudget("ingame_server_info_snapshot_text", TextBudgetInput, m_IngameTextFrameBudget);
	m_IngameTextFrameBudget.m_TextContainerTokens = std::max(1, m_IngameTextFrameBudget.m_TextContainerTokens);

	const CServerInfo &CurrentServerInfo = Client()->ServerInfo();

	MainView.Margin(10.0f, &MainView);
	const auto Layout = QmServerInfoGeometry::Layout(MainView, g_Config.m_QmMapTags != 0);
	CUIRect ServerInfo = QmServerInfoGeometry::ContentRect(Layout.m_Server);
	CUIRect GameInfo = QmServerInfoGeometry::ContentRect(Layout.m_Game);
	CUIRect Motd = QmServerInfoGeometry::ContentRect(Layout.m_Motd);
	const float ServerScale = QmServerInfoGeometry::FitScale(ServerInfo, 280.0f, QmServerInfoGeometry::ServerContentHeight(GameClient()->m_Snap.m_pLocalInfo != nullptr, ServerBrowser()->Community(CurrentServerInfo.m_aCommunityId) != nullptr));
	const auto *pGameInfoObj = GameClient()->m_Snap.m_pGameInfoObj;
	const int OptionalFields = pGameInfoObj ? (int)(pGameInfoObj->m_ScoreLimit != 0) + (int)(pGameInfoObj->m_TimeLimit != 0) + (int)(pGameInfoObj->m_RoundCurrent && pGameInfoObj->m_RoundNum) : 0;
	const float GameScale = QmServerInfoGeometry::FitScale(GameInfo, 280.0f, QmServerInfoGeometry::GameContentHeight(OptionalFields, GameClient()->m_GameInfo.m_DDRaceTeam, CurrentServerInfo.m_aMap[0] != '\0'));
	float FontSizeTitle = ui_token::server_info::TITLE_SIZE * ServerScale;
	float FontSizeBody = ui_token::server_info::BODY_SIZE * ServerScale;
	// 字段行高单独一档：字号缩小后行距不跟着缩到密排。
	const float FieldRowHeight = FontSizeBody * ui_token::server_info::ROW_HEIGHT_RATIO;
	float ServerInfoLabelWidth = ui_token::server_info::LABEL_WIDTH * ServerScale;
	SLabelProperties FieldProps;
	FieldProps.m_MinimumFontSize = 0.1f;

	CUIRect Label;
	ServerInfo.HSplitTop(FontSizeTitle, &Label, &ServerInfo);
	ServerInfo.HSplitTop(ui_token::server_info::TITLE_GAP * ServerScale, nullptr, &ServerInfo);
	ServerInfo.HSplitTop(FieldRowHeight, &Label, &ServerInfo);
	ServerInfo.HSplitTop(ui_token::server_info::NAME_GAP * ServerScale, nullptr, &ServerInfo);
	RequestSnapshotTextContainer("ingame-server-info-name-value", &Label, CurrentServerInfo.m_aName, FontSizeBody, TEXTALIGN_ML, FieldProps);

	ServerInfo.HSplitTop(FieldRowHeight, &Label, &ServerInfo);
	char aBuf[256];
	auto RequestServerInfoField = [&](const char *pValueTextId, CUIRect *pRow, const char *pValueText) {
		CUIRect LabelRect, ValueRect;
		pRow->VSplitLeft(ServerInfoLabelWidth, &LabelRect, &ValueRect);
		RequestSnapshotTextContainer(pValueTextId, &ValueRect, pValueText, FontSizeBody, TEXTALIGN_ML, FieldProps);
	};
	RequestServerInfoField("ingame-server-info-address-value", &Label, CurrentServerInfo.m_aAddress);

	if(GameClient()->m_Snap.m_pLocalInfo)
	{
		ServerInfo.HSplitTop(FieldRowHeight, &Label, &ServerInfo);
		str_format(aBuf, sizeof(aBuf), "%d", GameClient()->m_Snap.m_pLocalInfo->m_Latency);
		RequestServerInfoField("ingame-server-info-ping-value", &Label, aBuf);
	}

	ServerInfo.HSplitTop(FieldRowHeight, &Label, &ServerInfo);
	RequestServerInfoField("ingame-server-info-version-value", &Label, CurrentServerInfo.m_aVersion);
	ServerInfo.HSplitTop(FieldRowHeight, &Label, &ServerInfo);
	RequestServerInfoField("ingame-server-info-password-value", &Label, CurrentServerInfo.m_Flags & SERVER_FLAG_PASSWORD ? Localize("Yes") : Localize("No"));

	FontSizeTitle = ui_token::server_info::TITLE_SIZE * GameScale;
	FontSizeBody = ui_token::server_info::BODY_SIZE * GameScale;
	ServerInfoLabelWidth = ui_token::server_info::LABEL_WIDTH * GameScale;
	// 游戏信息列的字段行高同样按本列缩放重算（与服务器列的 FieldRowHeight 分开）。
	const float GameFieldRowHeight = FontSizeBody * ui_token::server_info::ROW_HEIGHT_RATIO;
	GameInfo.HSplitTop(FontSizeTitle, &Label, &GameInfo);
	GameInfo.HSplitTop(ui_token::server_info::TITLE_GAP * GameScale, nullptr, &GameInfo);
	GameInfo.HSplitTop(GameFieldRowHeight, &Label, &GameInfo);
	RequestServerInfoField("ingame-game-info-type-value", &Label, CurrentServerInfo.m_aGameType);
	GameInfo.HSplitTop(GameFieldRowHeight, &Label, &GameInfo);
	RequestServerInfoField("ingame-game-info-map-value", &Label, CurrentServerInfo.m_aMap);

	if(pGameInfoObj)
	{
		if(pGameInfoObj->m_ScoreLimit)
		{
			GameInfo.HSplitTop(GameFieldRowHeight, &Label, &GameInfo);
			str_format(aBuf, sizeof(aBuf), "%d", pGameInfoObj->m_ScoreLimit);
			RequestServerInfoField("ingame-game-info-score-limit-value", &Label, aBuf);
		}
		if(pGameInfoObj->m_TimeLimit)
		{
			GameInfo.HSplitTop(GameFieldRowHeight, &Label, &GameInfo);
			str_format(aBuf, sizeof(aBuf), "%d min", pGameInfoObj->m_TimeLimit);
			RequestServerInfoField("ingame-game-info-time-limit-value", &Label, aBuf);
		}
		if(pGameInfoObj->m_RoundCurrent && pGameInfoObj->m_RoundNum)
		{
			GameInfo.HSplitTop(GameFieldRowHeight, &Label, &GameInfo);
			str_format(aBuf, sizeof(aBuf), "%d/%d", pGameInfoObj->m_RoundCurrent, pGameInfoObj->m_RoundNum);
			RequestServerInfoField("ingame-game-info-round-value", &Label, aBuf);
		}
	}

	if(GameClient()->m_GameInfo.m_DDRaceTeam)
	{
		const char *pTeamMode = nullptr;
		switch(Config()->m_SvTeam)
		{
		case SV_TEAM_FORBIDDEN: pTeamMode = Localize("forbidden", "Team status"); break;
		case SV_TEAM_ALLOWED: pTeamMode = g_Config.m_SvSoloServer ? Localize("solo", "Team status") : Localize("allowed", "Team status"); break;
		case SV_TEAM_MANDATORY: pTeamMode = Localize("required", "Team status"); break;
		case SV_TEAM_FORCED_SOLO: pTeamMode = Localize("solo", "Team status"); break;
		default: pTeamMode = "";
		}
		GameInfo.HSplitTop(GameFieldRowHeight, &Label, &GameInfo);
		RequestServerInfoField("ingame-game-info-teams-value", &Label, pTeamMode);
	}

	GameInfo.HSplitTop(GameFieldRowHeight, &Label, &GameInfo);
	str_format(aBuf, sizeof(aBuf), "%d/%d", GameClient()->m_Snap.m_NumPlayers, CurrentServerInfo.m_MaxClients);
	RequestServerInfoField("ingame-game-info-players-value", &Label, aBuf);

	CUIRect MotdHeader;
	const float MotdScale = QmServerInfoGeometry::FitScale(Motd, ui_token::motd::DESIGN_WIDTH, ui_token::motd::DESIGN_HEIGHT);
	Motd.HSplitTop(ui_token::motd::TITLE_HEIGHT_RATIO * MotdFontSize * MotdScale, &MotdHeader, &Motd);
	Motd.HSplitTop(ui_token::motd::TITLE_GAP * MotdScale, nullptr, &Motd);
	RequestIngameMotdParagraphCache(Motd, MotdFontSize);

	if(QmPerfEnabled())
	{
		char aPayload[192];
		str_format(aPayload, sizeof(aPayload), "event=server_info_text_prepare frame=%" PRIu64 " pending_snapshot=%d motd_pending=%d", (uint64_t)Client()->PerfFrame(), (int)m_SnapshotTextPending.size(), m_IngameMotdParagraphCache.m_Pending ? 1 : 0);
		QmPerfLogPayload("perf/text", aPayload, Client(), "game");
	}
}

namespace
{
	// 公告（MOTD）逐行排版状态：普通行沿用文本排版，框线行按统一格子逐字形发出。
	// 只在公告文本 / 内容宽度 / 字号变化时重算，重算结果按 token 分摊到多帧
	// （与整段文本容器同一套预算节奏），成型后就是一个容器，渲染期零重排。
	struct SIngameMotdLayoutBuild
	{
		bool m_Valid = false;
		unsigned m_TextHash = 0;
		int64_t m_UpdateTime = -1;
		uint64_t m_PendingFrame = 0;
		uint64_t m_GlyphAtlasRevision = 0;
		float m_Width = 0.0f;
		float m_FontSize = 0.0f;
		QmMotdLayout::SLayout m_Layout;
		int m_Row = 0;
		int m_RowGlyph = 0;
		int m_RowByteOffset = 0;
		float m_RowTop = 0.0f;
		float m_ContentWidth = 0.0f;
		bool m_NeedsUpload = false;
		CTextCursor m_RowCursor;
	};
	SIngameMotdLayoutBuild s_IngameMotdLayoutBuild;

	// 已完成（可渲染）容器的内容尺寸：同一个容器里既有普通行也有框线行，
	// 容器自身的 bounding box 只反映最后一次追加，缩放必须用这里记下的实测值。
	float s_IngameMotdContentWidth = 0.0f;
	float s_IngameMotdContentHeight = 0.0f;
	uint64_t s_IngameMotdContentGlyphAtlasRevision = 0;

	// 框线字形的自然推进与行高由字体实测：换字号或换字体后仍然首尾相接，不写死像素。
	void MeasureIngameMotdBoxMetrics(ITextRender *pTextRender, float FontSize, float &CellAdvance, float &LineHeight)
	{
		// 行距在这里放宽一次：公告正文是多行长文，行贴行读起来吃力；
		// 框线格宽仍取字体自然推进，所以方框笔画不会被拉长。
		LineHeight = pTextRender->TextBoundingBox(FontSize, "─").m_H * ui_token::motd::LINE_SPACING_RATIO;
		// 两个字形与一个字形的最长行宽之差就是一个字形的推进，抵消首尾字形的处理差异。
		const float MeasuredAdvance = pTextRender->TextWidth(FontSize, "──") - pTextRender->TextWidth(FontSize, "─");
		// 格宽向下取整：文本容器会把每个字形起点对齐到一个假屏幕像素上，
		// 格宽取整后每一格都落在同一像素网格；宁可让笔画多重叠不到一像素，
		// 也不让取整在格与格之间渗出缝（那正是「竹子有节」的成因）。
		CellAdvance = MeasuredAdvance >= 1.0f ? (float)round_truncate(MeasuredAdvance) : 0.0f;
		if(CellAdvance <= 0.0f)
			CellAdvance = LineHeight; // 字体缺这两个字形时退回方形格子，至少不重叠
	}

	void ResetIngameMotdLayoutProgress()
	{
		SIngameMotdLayoutBuild &Build = s_IngameMotdLayoutBuild;
		Build.m_Row = 0;
		Build.m_RowGlyph = 0;
		Build.m_RowByteOffset = 0;
		Build.m_RowTop = 0.0f;
		Build.m_ContentWidth = 0.0f;
		Build.m_NeedsUpload = false;
		Build.m_RowCursor = CTextCursor();
	}

	// 保证逐行排版与当前公告文本一致；换文本时丢掉半成品容器，从头开始。
	void EnsureIngameMotdLayout(ITextRender *pTextRender, STextContainerIndex &BuildContainer, const char *pMotd, unsigned TextHash, int64_t UpdateTime, uint64_t PendingFrame, float Width, float FontSize)
	{
		SIngameMotdLayoutBuild &Build = s_IngameMotdLayoutBuild;
		const uint64_t GlyphAtlasRevision = pTextRender->GlyphAtlasRevision();
		// 空行会推进排版，但不会创建容器。用请求和字形图集版本判断是否要重新开始。
		if(Build.m_Valid &&
			Build.m_TextHash == TextHash &&
			Build.m_UpdateTime == UpdateTime &&
			Build.m_PendingFrame == PendingFrame &&
			Build.m_GlyphAtlasRevision == GlyphAtlasRevision &&
			absolute(Build.m_Width - Width) < 0.01f &&
			absolute(Build.m_FontSize - FontSize) < 0.01f)
			return;

		pTextRender->DeleteTextContainer(BuildContainer);
		float CellAdvance = 0.0f;
		float LineHeight = 0.0f;
		MeasureIngameMotdBoxMetrics(pTextRender, FontSize, CellAdvance, LineHeight);
		Build.m_Layout = QmMotdLayout::Build(pMotd, Width, CellAdvance, LineHeight);
		Build.m_Valid = true;
		Build.m_TextHash = TextHash;
		Build.m_UpdateTime = UpdateTime;
		Build.m_PendingFrame = PendingFrame;
		Build.m_GlyphAtlasRevision = GlyphAtlasRevision;
		Build.m_Width = Width;
		Build.m_FontSize = FontSize;
		ResetIngameMotdLayoutProgress();
	}

	bool IngameMotdLayoutComplete()
	{
		return s_IngameMotdLayoutBuild.m_Row >= s_IngameMotdLayoutBuild.m_Layout.LineCount();
	}

	float IngameMotdLayoutHeight()
	{
		return s_IngameMotdLayoutBuild.m_RowTop;
	}

	float IngameMotdLayoutContentWidth()
	{
		return s_IngameMotdLayoutBuild.m_ContentWidth;
	}

	// 每步最多追加一段普通正文或一批框线字形。空行只推进行高。
	void StepIngameMotdLayout(ITextRender *pTextRender, STextContainerIndex &BuildContainer, const char *pMotd, float Width, float FontSize, int ChunkBytes)
	{
		SIngameMotdLayoutBuild &Build = s_IngameMotdLayoutBuild;
		const auto &vLines = Build.m_Layout.m_vLines;
		while(Build.m_Row < (int)vLines.size() && vLines[Build.m_Row].m_ByteLength == 0)
		{
			++Build.m_Row;
			Build.m_RowTop += Build.m_Layout.m_LineHeight;
		}
		if(Build.m_Row >= (int)vLines.size())
			return;

		const CUiScopedTextRenderState TextState(*pTextRender);
		pTextRender->SetRenderFlags(pTextRender->GetRenderFlags() | TEXT_RENDER_FLAG_NO_AUTOMATIC_QUAD_UPLOAD);
		const QmMotdLayout::SLine &Line = vLines[Build.m_Row];
		if(Line.m_Mode == QmMotdLayout::ELineMode::BOX)
		{
			// 框线行：一格一字形。字形按格子位置显式定位，所以相邻横线首尾相接，
			// 不会像普通文本排版那样被字距切成一节一节。
			int EmittedGlyphs = 0;
			for(; Build.m_RowGlyph < Line.m_VisibleGlyphCount && EmittedGlyphs < ui_token::motd::BOX_GLYPHS_PER_STEP;)
			{
				const int GlyphOffset = Line.m_ByteOffset + Build.m_RowByteOffset;
				const int GlyphBytes = str_utf8_forward(pMotd, GlyphOffset) - GlyphOffset;
				if(GlyphBytes <= 0)
					break;

				CTextCursor GlyphCursor;
				GlyphCursor.m_FontSize = FontSize;
				GlyphCursor.SetPosition(vec2((float)Build.m_RowGlyph * Line.m_Advance, Build.m_RowTop));
				if(pTextRender->CreateOrAppendTextContainer(BuildContainer, &GlyphCursor, pMotd + GlyphOffset, GlyphBytes))
					Build.m_NeedsUpload = true;
				Build.m_RowByteOffset += GlyphBytes;
				Build.m_RowGlyph++;
				++EmittedGlyphs;
			}
			// 预算用完但本行还没发完：保持行内进度，下一帧接着发。
			if(Build.m_RowGlyph < Line.m_VisibleGlyphCount)
				return;
			Build.m_ContentWidth = std::max(Build.m_ContentWidth, (float)Line.m_VisibleGlyphCount * Line.m_Advance);
			Build.m_Row++;
			Build.m_RowGlyph = 0;
			Build.m_RowByteOffset = 0;
			Build.m_RowTop += Build.m_Layout.m_LineHeight;
			return;
		}

		// 普通行：沿用文本排版的自然推进与换行，只把预算拆细，不改排版结果。
		if(Build.m_RowByteOffset < Line.m_ByteLength)
		{
			const int ChunkStart = Line.m_ByteOffset + Build.m_RowByteOffset;
			int ChunkLength = std::min(ChunkBytes, Line.m_ByteLength - Build.m_RowByteOffset);
			if(ChunkStart + ChunkLength < Line.m_ByteOffset + Line.m_ByteLength)
			{
				while(ChunkLength > 0 && !str_utf8_isstart(pMotd[ChunkStart + ChunkLength]))
					--ChunkLength;
				if(ChunkLength <= 0)
					ChunkLength = str_utf8_forward(pMotd, ChunkStart) - ChunkStart;
			}

			if(Build.m_RowByteOffset == 0)
			{
				// 行首重新定位光标：普通行从内容左边缘起排，宽度按内容区，允许换行。
				Build.m_RowCursor = CTextCursor();
				Build.m_RowCursor.m_FontSize = FontSize;
				Build.m_RowCursor.m_LineWidth = Width;
				Build.m_RowCursor.SetPosition(vec2(0.0f, Build.m_RowTop));
			}

			if(pTextRender->CreateOrAppendTextContainer(BuildContainer, &Build.m_RowCursor, pMotd + ChunkStart, ChunkLength))
				Build.m_NeedsUpload = true;
			Build.m_RowByteOffset += ChunkLength;
			Build.m_ContentWidth = std::max(Build.m_ContentWidth, Build.m_RowCursor.m_LongestLineWidth);

			if(Build.m_RowByteOffset >= Line.m_ByteLength)
			{
				// 引擎把光标 m_Y 停在「刚结束那一行的行顶」，不会自动补一行高度；
				// 行顶推进必须显式加上实测行高 × 该行占用的视觉行数，否则下一行会叠在同一 y。
				Build.m_RowTop += Build.m_Layout.m_LineHeight * (float)std::max(1, Build.m_RowCursor.m_LineCount);
				Build.m_Row++;
				Build.m_RowByteOffset = 0;
			}
		}
	}
} // namespace

bool CMenus::RequestIngameMotdParagraphCache(CUIRect Motd, float FontSize)
{
	const char *pMotd = GameClient()->m_Motd.ServerMotd();
	const bool Empty = pMotd[0] == '\0';
	const bool CacheHit = !Empty && IngameMotdParagraphCacheMatches(Motd, FontSize);
	if(Empty || CacheHit)
	{
		if(m_IngameMotdParagraphCache.m_Pending)
		{
			TextRender()->DeleteTextContainer(m_IngameMotdParagraphCache.m_BuildTextContainerIndex);
			m_IngameMotdParagraphCache.m_Pending = false;
			s_IngameMotdLayoutBuild.m_Valid = false;
		}
		if(Empty && m_IngameMotdParagraphCache.m_Valid)
		{
			TextRender()->DeleteTextContainer(m_MotdTextContainerIndex);
			m_IngameMotdParagraphCache.m_Valid = false;
		}
		return CacheHit;
	}

	const unsigned TextHash = str_quickhash(pMotd);
	const int64_t UpdateTime = GameClient()->m_Motd.ServerMotdUpdateTime();
	if(!m_IngameMotdParagraphCache.m_Pending ||
		m_IngameMotdParagraphCache.m_PendingTextHash != TextHash ||
		m_IngameMotdParagraphCache.m_PendingUpdateTime != UpdateTime ||
		absolute(m_IngameMotdParagraphCache.m_PendingWidth - Motd.w) >= 0.01f ||
		absolute(m_IngameMotdParagraphCache.m_PendingFontSize - FontSize) >= 0.01f)
	{
		TextRender()->DeleteTextContainer(m_IngameMotdParagraphCache.m_BuildTextContainerIndex);
		m_IngameMotdParagraphCache.m_PendingTextHash = TextHash;
		m_IngameMotdParagraphCache.m_PendingUpdateTime = UpdateTime;
		m_IngameMotdParagraphCache.m_PendingRect = Motd;
		m_IngameMotdParagraphCache.m_PendingWidth = Motd.w;
		m_IngameMotdParagraphCache.m_PendingFontSize = FontSize;
		m_IngameMotdParagraphCache.m_PendingFrame = Client()->PerfFrame();
	}
	m_IngameMotdParagraphCache.m_Pending = true;
	return false;
}

bool CMenus::IngameMotdParagraphCacheMatches(CUIRect Motd, float FontSize) const
{
	const char *pMotd = GameClient()->m_Motd.ServerMotd();
	const unsigned TextHash = str_quickhash(pMotd);
	const int64_t UpdateTime = GameClient()->m_Motd.ServerMotdUpdateTime();
	return m_IngameMotdParagraphCache.m_Valid &&
	       s_IngameMotdContentGlyphAtlasRevision == TextRender()->GlyphAtlasRevision() &&
	       m_IngameMotdParagraphCache.m_TextHash == TextHash &&
	       m_IngameMotdParagraphCache.m_UpdateTime == UpdateTime &&
	       absolute(m_IngameMotdParagraphCache.m_Width - Motd.w) < 0.01f &&
	       absolute(m_IngameMotdParagraphCache.m_FontSize - FontSize) < 0.01f;
}

void CMenus::DrainIngameMotdParagraphCache(CUIRect Motd, float FontSize, bool Visible)
{
	const char *pMotd = GameClient()->m_Motd.ServerMotd();
	const unsigned TextHash = str_quickhash(pMotd);
	const int64_t UpdateTime = GameClient()->m_Motd.ServerMotdUpdateTime();
	const bool CacheHit = IngameMotdParagraphCacheMatches(Motd, FontSize);
	double ParagraphLayoutMs = 0.0;
	bool BudgetBlocked = false;
	bool CacheMiss = false;
	if(!CacheHit && m_IngameMotdParagraphCache.m_Pending)
	{
		CacheMiss = true;
		const uint64_t Frame = Client()->PerfFrame();
		const bool PendingMatches =
			m_IngameMotdParagraphCache.m_PendingTextHash == TextHash &&
			m_IngameMotdParagraphCache.m_PendingUpdateTime == UpdateTime &&
			absolute(m_IngameMotdParagraphCache.m_PendingWidth - Motd.w) < 0.01f &&
			absolute(m_IngameMotdParagraphCache.m_PendingFontSize - FontSize) < 0.01f;
		if(!PendingMatches)
		{
			TextRender()->DeleteTextContainer(m_IngameMotdParagraphCache.m_BuildTextContainerIndex);
			m_IngameMotdParagraphCache.m_PendingTextHash = TextHash;
			m_IngameMotdParagraphCache.m_PendingUpdateTime = UpdateTime;
			m_IngameMotdParagraphCache.m_PendingRect = Motd;
			m_IngameMotdParagraphCache.m_PendingWidth = Motd.w;
			m_IngameMotdParagraphCache.m_PendingFontSize = FontSize;
			m_IngameMotdParagraphCache.m_PendingFrame = Frame;
			BudgetBlocked = true;
		}
		const int ParagraphLayoutTokens = m_IngameTextFrameBudget.m_ParagraphLayoutTokens;
		if(!QmMotdLayout::CanAdvanceParagraph(Visible, Frame <= m_IngameMotdParagraphCache.m_PendingFrame, ParagraphLayoutTokens))
		{
			BudgetBlocked = true;
		}
		else
		{
			if(m_IngameTextFrameBudget.m_ParagraphLayoutTokens > 0)
				--m_IngameTextFrameBudget.m_ParagraphLayoutTokens;
			const auto LayoutStart = time_get_nanoseconds();
			// 逐行排版：文本/宽度/字号没变时不重算；重算后的进度按 token 分摊到多帧。
			EnsureIngameMotdLayout(TextRender(), m_IngameMotdParagraphCache.m_BuildTextContainerIndex, pMotd, TextHash, UpdateTime, m_IngameMotdParagraphCache.m_PendingFrame, Motd.w, FontSize);
			StepIngameMotdLayout(TextRender(), m_IngameMotdParagraphCache.m_BuildTextContainerIndex, pMotd, Motd.w, FontSize, SIngameMotdParagraphCache::INGAME_MOTD_PARAGRAPH_CHUNK_BYTES);
			ParagraphLayoutMs = std::chrono::duration<double, std::milli>(time_get_nanoseconds() - LayoutStart).count();

			if(IngameMotdLayoutComplete())
			{
				if(s_IngameMotdLayoutBuild.m_NeedsUpload)
					TextRender()->UploadTextContainer(m_IngameMotdParagraphCache.m_BuildTextContainerIndex);
				// 构建期间保留旧容器，完成后移交新容器的所有权。
				TextRender()->DeleteTextContainer(m_MotdTextContainerIndex);
				std::swap(m_MotdTextContainerIndex, m_IngameMotdParagraphCache.m_BuildTextContainerIndex);
				m_IngameMotdParagraphCache.m_BuildTextContainerIndex.Reset();
				// 内容尺寸按逐行实测提交：渲染期只做缩放，不再重排。
				s_IngameMotdContentWidth = IngameMotdLayoutContentWidth();
				s_IngameMotdContentHeight = IngameMotdLayoutHeight();
				s_IngameMotdContentGlyphAtlasRevision = s_IngameMotdLayoutBuild.m_GlyphAtlasRevision;
				s_IngameMotdLayoutBuild.m_Valid = false;
				m_IngameMotdParagraphCache.m_TextHash = TextHash;
				m_IngameMotdParagraphCache.m_UpdateTime = UpdateTime;
				m_IngameMotdParagraphCache.m_Width = Motd.w;
				m_IngameMotdParagraphCache.m_FontSize = FontSize;
				m_IngameMotdParagraphCache.m_Valid = true;
				m_IngameMotdParagraphCache.m_Pending = false;
			}
		}
	}
	if(QmPerfEnabled())
	{
		if(CacheHit || CacheMiss || BudgetBlocked || ParagraphLayoutMs >= QmPerfThresholdMs())
		{
			char aPayload[256];
			str_format(aPayload, sizeof(aPayload),
				"event=text_runtime_budget page=game operation=ingame_server_info frame=%" PRIu64 " paragraph_cache_hit=%d paragraph_cache_miss=%d paragraph_budget_blocked=%d paragraph_layout_ms=%.3f",
				(uint64_t)Client()->PerfFrame(), CacheHit ? 1 : 0, CacheMiss ? 1 : 0, BudgetBlocked ? 1 : 0, ParagraphLayoutMs);
			QmPerfLogPayload("perf/text", aPayload, Client(), "game");
		}
	}
}

bool CMenus::RenderIngameMotdParagraph(CUIRect Motd)
{
	SIngameMotdLayoutBuild &Build = s_IngameMotdLayoutBuild;
	auto &Cache = m_IngameMotdParagraphCache;
	const bool CompleteReady = Cache.m_Valid && m_MotdTextContainerIndex.Valid();
	const bool PartialReady = Cache.m_Pending && Build.m_Valid && Cache.m_BuildTextContainerIndex.Valid();
	const auto Source = QmMotdLayout::SelectParagraphSource(CompleteReady, PartialReady, Cache.m_TextHash == Cache.m_PendingTextHash);
	if(Source == QmMotdLayout::EParagraphSource::NONE)
		return false;

	const bool ShowBuild = Source == QmMotdLayout::EParagraphSource::BUILDING;
	const STextContainerIndex &Container = ShowBuild ? Cache.m_BuildTextContainerIndex : m_MotdTextContainerIndex;
	float ContentWidth = s_IngameMotdContentWidth;
	float ContentHeight = s_IngameMotdContentHeight;
	if(ShowBuild)
	{
		// 预留后续行的高度，已知的普通行换行量也计入缩放。
		const int CurrentRowLineCount = Build.m_RowByteOffset > 0 && Build.m_RowGlyph == 0 ? Build.m_RowCursor.m_LineCount : 1;
		ContentHeight = Build.m_Layout.PreviewHeight(Build.m_Row, Build.m_RowTop, CurrentRowLineCount);
		ContentWidth = Build.m_ContentWidth;
	}
	const float Scale = QmServerInfoGeometry::FitScale(Motd, ContentWidth, ContentHeight);
	if(Scale <= 0.0f)
		return false;
	if(ShowBuild && Build.m_NeedsUpload)
	{
		// 追加框线后的顶点统一上传，避免同一批中的每个字形都重传整个容器。
		TextRender()->UploadTextContainer(Container);
		Build.m_NeedsUpload = false;
	}

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	Graphics()->MapScreen((ScreenX0 - Motd.x) / Scale, (ScreenY0 - Motd.y) / Scale, (ScreenX1 - Motd.x) / Scale, (ScreenY1 - Motd.y) / Scale);
	TextRender()->RenderTextContainer(Container, TextRender()->DefaultTextColor(), TextRender()->DefaultTextOutlineColor(), 0.0f, 0.0f);
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
	return true;
}

void CMenus::DrainIngameUiSnapshotTextRuntime()
{
	DrainSnapshotTextContainers();
}

void CMenus::DrainIngameUiTextRuntime(bool MotdVisible)
{
	DrainIngameUiSnapshotTextRuntime();
	if(m_IngameMotdParagraphCache.m_Pending)
	{
		DrainIngameMotdParagraphCache(m_IngameMotdParagraphCache.m_PendingRect, m_IngameMotdParagraphCache.m_PendingFontSize, MotdVisible);
	}
}

void CMenus::RenderServerInfo(CUIRect MainView)
{
	const bool PreviousServerInfoRenderActive = m_IngameServerInfoRenderActive;
	m_IngameServerInfoRenderActive = true;

	const CServerInfo &CurrentServerInfo = Client()->ServerInfo();
	SSettingsAdaptiveBudgetInput TextBudgetInput;
	TextBudgetInput.m_FrameId = Client()->PerfFrame();
	str_copy(TextBudgetInput.m_aOperation, "ingame_server_info", sizeof(TextBudgetInput.m_aOperation));
	str_copy(TextBudgetInput.m_aPage, "game", sizeof(TextBudgetInput.m_aPage));
	str_copy(TextBudgetInput.m_aTab, "server_info", sizeof(TextBudgetInput.m_aTab));
	str_copy(TextBudgetInput.m_aContext, SettingsPerfContextName(), sizeof(TextBudgetInput.m_aContext));
	TextBudgetInput.m_FrameMsAverage = QmUiCpuMsAverage();
	TextBudgetInput.m_FrameMsP95 = QmUiCpuMsP95();
	TextBudgetInput.m_TargetFrameMs = QmUiTargetFrameMs();
	TextBudgetInput.m_BackgroundBacklog = std::max(1, (int)m_SnapshotTextPending.size() + (m_IngameMotdParagraphCache.m_Pending ? 1 : 0));
	TextBudgetInput.m_VisibleWaiting = m_IngameMotdParagraphCache.m_Pending ? 2 : 1;
	PrepareSettingsAdaptiveBudgetInput(TextBudgetInput);
	m_IngameTextFrameBudget = GameClient()->FrameScheduler()->ComputeBudget(EFrameSchedulerConsumer::IngameServerInfo, TextBudgetInput);
	LogSettingsAdaptiveBudget("ingame_server_info_snapshot_text", TextBudgetInput, m_IngameTextFrameBudget);
	m_IngameTextFrameBudget.m_TextContainerTokens = std::max(1, m_IngameTextFrameBudget.m_TextContainerTokens);

	AddMenuHitRegion(MainView);
	MainView.Draw(ms_ColorTabbarActive, MenuShellCorners(), 10.0f);
	MainView.Margin(10.0f, &MainView);
	const bool ShowTags = g_Config.m_QmMapTags != 0;
	const auto Layout = QmServerInfoGeometry::Layout(MainView, ShowTags);
	CUIRect ServerInfo = Layout.m_Server;
	CUIRect GameInfo = Layout.m_Game;
	const CCommunity *pCommunity = ServerBrowser()->Community(CurrentServerInfo.m_aCommunityId);

	ServerInfo.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f), IGraphics::CORNER_ALL, ui_token::server_info::CARD_RADIUS);
	ServerInfo = QmServerInfoGeometry::ContentRect(ServerInfo);
	const float ServerScale = QmServerInfoGeometry::FitScale(ServerInfo, 280.0f, QmServerInfoGeometry::ServerContentHeight(GameClient()->m_Snap.m_pLocalInfo != nullptr, pCommunity != nullptr));
	float FontSizeTitle = ui_token::server_info::TITLE_SIZE * ServerScale;
	float FontSizeBody = ui_token::server_info::BODY_SIZE * ServerScale;
	float ServerInfoLabelWidth = ui_token::server_info::LABEL_WIDTH * ServerScale;
	// 字段行高：字号缩小后行距不跟着缩到密排。
	const float FieldRowHeight = FontSizeBody * ui_token::server_info::ROW_HEIGHT_RATIO;
	SLabelProperties FieldProps;
	FieldProps.m_MinimumFontSize = 0.1f;
	if(!m_MenuTextPlanCollecting)
		Ui()->ClipEnable(&ServerInfo);

	CUIRect Label;
	ServerInfo.HSplitTop(FontSizeTitle, &Label, &ServerInfo);
	ServerInfo.HSplitTop(ui_token::server_info::TITLE_GAP * ServerScale, nullptr, &ServerInfo);
	DoIngameMenuTitleLabel(PAGE_SERVER_INFO, "ingame-server-info-title", &Label, Localize("Server info"), FontSizeTitle, TEXTALIGN_ML, FieldProps);

	// 整张服务器信息卡与游戏信息卡使用同一档自适应行距；底部操作区先预留，
	// 字段行按可用高度收窄行距，避免字段之间退化成硬编码密排。
	CUIRect Actions;
	ServerInfo.HSplitBottom(70.0f * ServerScale, &ServerInfo, &Actions);
	const int ServerFixedRows = 4 + (GameClient()->m_Snap.m_pLocalInfo ? 1 : 0) + (pCommunity != nullptr ? 1 : 0);
	const float ServerDesiredRowGap = ui_token::settings::RowGap(FontSizeBody * (ui_token::settings::ROW_GAP / ui_token::font::BODY));
	const float ServerRowGap = ServerFixedRows > 1 ? std::min(ServerDesiredRowGap, std::max(0.0f, (ServerInfo.h - ServerFixedRows * FieldRowHeight) / (ServerFixedRows - 1))) : ServerDesiredRowGap;
	bool ServerHasPreviousField = false;
	const auto NextServerFieldRow = [&](CUIRect &Row) {
		if(ServerHasPreviousField && ServerRowGap > 0.0f)
			ServerInfo.HSplitTop(ServerRowGap, nullptr, &ServerInfo);
		ServerInfo.HSplitTop(FieldRowHeight, &Row, &ServerInfo);
		ServerHasPreviousField = true;
	};

	NextServerFieldRow(Label);
	RenderIngameServerInfoValueCached("ingame-server-info-name-value", m_IngameServerInfoTextSnapshot.m_ServerNameHash, &Label, CurrentServerInfo.m_aName, FontSizeBody, TEXTALIGN_ML, FieldProps);

	NextServerFieldRow(Label);
	char aBuf[256];
	auto DoServerInfoField = [&](const char *pLabelTextId, const char *pValueTextId, unsigned &ValueHash, CUIRect *pRow, const char *pLabelText, const char *pValueText) {
		char aLabel[128];
		str_format(aLabel, sizeof(aLabel), "%s:", pLabelText);
		CUIRect LabelRect, ValueRect;
		pRow->VSplitLeft(ServerInfoLabelWidth, &LabelRect, &ValueRect);
		DoIngameMenuLabel(PAGE_SERVER_INFO, pLabelTextId, &LabelRect, aLabel, FontSizeBody, TEXTALIGN_ML, FieldProps);
		RenderIngameServerInfoValueCached(pValueTextId, ValueHash, &ValueRect, pValueText, FontSizeBody, TEXTALIGN_ML, FieldProps);
	};
	DoServerInfoField("ingame-server-info-address-label", "ingame-server-info-address-value", m_IngameServerInfoTextSnapshot.m_AddressHash, &Label, Localize("Address"), CurrentServerInfo.m_aAddress);

	if(GameClient()->m_Snap.m_pLocalInfo)
	{
		NextServerFieldRow(Label);
		str_format(aBuf, sizeof(aBuf), "%d", GameClient()->m_Snap.m_pLocalInfo->m_Latency);
		DoServerInfoField("ingame-server-info-ping-label", "ingame-server-info-ping-value", m_IngameServerInfoTextSnapshot.m_PingHash, &Label, Localize("Ping"), aBuf);
	}

	NextServerFieldRow(Label);
	DoServerInfoField("ingame-server-info-version-label", "ingame-server-info-version-value", m_IngameServerInfoTextSnapshot.m_VersionHash, &Label, Localize("Version"), CurrentServerInfo.m_aVersion);

	NextServerFieldRow(Label);
	DoServerInfoField("ingame-server-info-password-label", "ingame-server-info-password-value", m_IngameServerInfoTextSnapshot.m_PasswordHash, &Label, Localize("Password"), CurrentServerInfo.m_Flags & SERVER_FLAG_PASSWORD ? Localize("Yes") : Localize("No"));

	if(pCommunity != nullptr)
	{
		NextServerFieldRow(Label);
		str_format(aBuf, sizeof(aBuf), "%s:", Localize("Community"));
		DoIngameMenuLabel(PAGE_SERVER_INFO, "ingame-server-info-community-label", &Label, aBuf, FontSizeBody, TEXTALIGN_ML, FieldProps);

		const CCommunityIcon *pIcon = m_CommunityIcons.Find(pCommunity->Id());
		if(pIcon != nullptr)
		{
			Label.VSplitLeft(ServerInfoLabelWidth, nullptr, &Label);
			Label.VSplitLeft(2.0f * Label.h, &Label, nullptr);
			m_CommunityIcons.Render(pIcon, Label, true);
			static char s_CommunityTooltipButtonId;
			Ui()->DoButtonLogic(&s_CommunityTooltipButtonId, 0, &Label, BUTTONFLAG_NONE);
			GameClient()->m_Tooltips.DoToolTip(&s_CommunityTooltipButtonId, &Label, pCommunity->Name());
		}
	}

	// 窄卡片中三个操作各占一行，避免收藏开关与复制按钮互相遮挡。
	// copy info button
	{
		CUIRect Button;
		const float CopyButtonHeight = ui_token::server_browser::INFO_COPY_BUTTON_HEIGHT * ServerScale;
		Actions.HSplitBottom(CopyButtonHeight, &Actions, &Button);
		Actions.HSplitBottom(ServerRowGap, &Actions, nullptr);
		static CButtonContainer s_CopyButton;
		// 与设置页按钮同一端头：尾部复制图标和文字作为一个整体居中，不再手写图标偏移。
		const ui_widget::SButtonTrailingIcon CopyIcon{
			EQmIcon::COPY,
			FONT_ICON_COPY,
			ui_token::server_browser::INFO_COPY_ICON_SIZE * ServerScale,
			ui_token::server_browser::INFO_COPY_ICON_GAP * ServerScale,
		};
		const IUiContext CopyContext = SettingsUiContext("ingame_server_info_copy", ServerScale);
		if(ui_widget::SecondaryButton(CopyContext, &s_CopyButton, Localize("Copy info"), Button, false, EUiButtonGeometry::CONTROL, false, &CopyIcon))
		{
			char aInfo[512];
			str_format(
				aInfo,
				sizeof(aInfo),
				"%s\n"
				"Address: ddnet://%s\n"
				"Map: %s\n"
				"My IGN: %s\n",
				CurrentServerInfo.m_aName,
				CurrentServerInfo.m_aAddress,
				CurrentServerInfo.m_aMap,
				Client()->PlayerName());
			Input()->SetClipboardText(aInfo);
		}
	}

	// 收藏状态先读出来：开关按新排版画在右列地图备注下方。
	const TRISTATE IsFavorite = Favorites()->IsFavorite(CurrentServerInfo.m_aAddresses, CurrentServerInfo.m_NumAddresses);
	const bool IsMapFavorite = GameClient()->m_QmMapLibrary.IsFavoriteMap(CurrentServerInfo.m_aMap);

	if(!m_MenuTextPlanCollecting)
		Ui()->ClipDisable();
	GameInfo.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f), IGraphics::CORNER_ALL, ui_token::server_info::CARD_RADIUS);
	GameInfo = QmServerInfoGeometry::ContentRect(GameInfo);
	if(!m_MenuTextPlanCollecting)
		Ui()->ClipEnable(&GameInfo);
	const auto *pGameInfoObj = GameClient()->m_Snap.m_pGameInfoObj;
	const int OptionalFields = pGameInfoObj ? (int)(pGameInfoObj->m_ScoreLimit != 0) + (int)(pGameInfoObj->m_TimeLimit != 0) + (int)(pGameInfoObj->m_RoundCurrent && pGameInfoObj->m_RoundNum) : 0;
	const float GameScale = QmServerInfoGeometry::FitScale(GameInfo, 280.0f, QmServerInfoGeometry::GameContentHeight(OptionalFields, GameClient()->m_GameInfo.m_DDRaceTeam, CurrentServerInfo.m_aMap[0] != '\0'));
	FontSizeTitle = ui_token::server_info::TITLE_SIZE * GameScale;
	FontSizeBody = ui_token::server_info::BODY_SIZE * GameScale;
	ServerInfoLabelWidth = ui_token::server_info::LABEL_WIDTH * GameScale;
	// 游戏信息列的字段行高同样按本列缩放重算。
	const float GameFieldRowHeight = FontSizeBody * ui_token::server_info::ROW_HEIGHT_RATIO;

	GameInfo.HSplitTop(FontSizeTitle, &Label, &GameInfo);
	GameInfo.HSplitTop(ui_token::server_info::TITLE_GAP * GameScale, nullptr, &GameInfo);
	DoIngameMenuTitleLabel(PAGE_SERVER_INFO, "ingame-game-info-title", &Label, Localize("Game info"), FontSizeTitle, TEXTALIGN_ML, FieldProps);

	// 整张卡片统一使用同一档自适应行距：按正文字号继承设置页行距比例，
	// 空间不足时按固定字段行数等比收窄，避免只有底部开关自带一档宽 gap。
	const int FixedFieldRows = 2 + OptionalFields + (GameClient()->m_GameInfo.m_DDRaceTeam ? 1 : 0) + 1;
	const float DesiredRowGap = ui_token::settings::RowGap(FontSizeBody * (ui_token::settings::ROW_GAP / ui_token::font::BODY));
	const float RowGap = FixedFieldRows > 1 ? std::min(DesiredRowGap, std::max(0.0f, (GameInfo.h - FixedFieldRows * GameFieldRowHeight) / (FixedFieldRows - 1))) : DesiredRowGap;
	bool HasPreviousField = false;
	const auto NextFieldRow = [&](CUIRect &Row) {
		if(HasPreviousField && RowGap > 0.0f)
			GameInfo.HSplitTop(RowGap, nullptr, &GameInfo);
		GameInfo.HSplitTop(GameFieldRowHeight, &Row, &GameInfo);
		HasPreviousField = true;
	};

	NextFieldRow(Label);
	DoServerInfoField("ingame-game-info-type-label", "ingame-game-info-type-value", m_IngameServerInfoTextSnapshot.m_GameTypeHash, &Label, Localize("Game type"), CurrentServerInfo.m_aGameType);

	NextFieldRow(Label);
	DoServerInfoField("ingame-game-info-map-label", "ingame-game-info-map-value", m_IngameServerInfoTextSnapshot.m_MapHash, &Label, Localize("Map"), CurrentServerInfo.m_aMap);

	if(pGameInfoObj)
	{
		if(pGameInfoObj->m_ScoreLimit)
		{
			NextFieldRow(Label);
			str_format(aBuf, sizeof(aBuf), "%d", pGameInfoObj->m_ScoreLimit);
			DoServerInfoField("ingame-game-info-score-limit-label", "ingame-game-info-score-limit-value", m_IngameServerInfoTextSnapshot.m_ScoreLimitHash, &Label, Localize("Score limit"), aBuf);
		}

		if(pGameInfoObj->m_TimeLimit)
		{
			NextFieldRow(Label);
			str_format(aBuf, sizeof(aBuf), "%d min", pGameInfoObj->m_TimeLimit);
			DoServerInfoField("ingame-game-info-time-limit-label", "ingame-game-info-time-limit-value", m_IngameServerInfoTextSnapshot.m_TimeLimitHash, &Label, Localize("Time limit"), aBuf);
		}

		if(pGameInfoObj->m_RoundCurrent && pGameInfoObj->m_RoundNum)
		{
			NextFieldRow(Label);
			str_format(aBuf, sizeof(aBuf), "%d/%d", pGameInfoObj->m_RoundCurrent, pGameInfoObj->m_RoundNum);
			DoServerInfoField("ingame-game-info-round-label", "ingame-game-info-round-value", m_IngameServerInfoTextSnapshot.m_RoundHash, &Label, Localize("Round"), aBuf);
		}
	}

	if(GameClient()->m_GameInfo.m_DDRaceTeam)
	{
		const char *pTeamMode = nullptr;
		switch(Config()->m_SvTeam)
		{
		case SV_TEAM_FORBIDDEN:
			pTeamMode = Localize("forbidden", "Team status");
			break;
		case SV_TEAM_ALLOWED:
			if(g_Config.m_SvSoloServer)
				pTeamMode = Localize("solo", "Team status");
			else
				pTeamMode = Localize("allowed", "Team status");
			break;
		case SV_TEAM_MANDATORY:
			pTeamMode = Localize("required", "Team status");
			break;
		case SV_TEAM_FORCED_SOLO:
			pTeamMode = Localize("solo", "Team status");
			break;
		default:
			dbg_assert_failed("unknown team mode");
		}
		const int MinTeamSize = GameClient()->MinTeamSize();
		const int MaxTeamSize = GameClient()->MaxTeamSize();
		if((Config()->m_SvTeam == SV_TEAM_ALLOWED || Config()->m_SvTeam == SV_TEAM_MANDATORY) && (MinTeamSize != DefaultConfig::SvMinTeamSize || MaxTeamSize != DefaultConfig::SvMaxTeamSize))
		{
			if(MinTeamSize != DefaultConfig::SvMinTeamSize && MaxTeamSize != DefaultConfig::SvMaxTeamSize)
				str_format(aBuf, sizeof(aBuf), "%s (%s %d, %s %d)", pTeamMode, Localize("minimum", "Team size"), MinTeamSize, Localize("maximum", "Team size"), MaxTeamSize);
			else if(MinTeamSize != DefaultConfig::SvMinTeamSize)
				str_format(aBuf, sizeof(aBuf), "%s (%s %d)", pTeamMode, Localize("minimum", "Team size"), MinTeamSize);
			else
				str_format(aBuf, sizeof(aBuf), "%s (%s %d)", pTeamMode, Localize("maximum", "Team size"), MaxTeamSize);
		}
		else
		{
			str_format(aBuf, sizeof(aBuf), "%s", pTeamMode);
		}
		NextFieldRow(Label);
		DoServerInfoField("ingame-game-info-teams-label", "ingame-game-info-teams-value", m_IngameServerInfoTextSnapshot.m_TeamsHash, &Label, Localize("Teams"), aBuf);
	}

	NextFieldRow(Label);
	str_format(aBuf, sizeof(aBuf), "%d/%d", GameClient()->m_Snap.m_NumPlayers, CurrentServerInfo.m_MaxClients);
	DoServerInfoField("ingame-game-info-players-label", "ingame-game-info-players-value", m_IngameServerInfoTextSnapshot.m_PlayersHash, &Label, Localize("Players"), aBuf);

	IUiContext ServerInfoTextInputCtx;
	ServerInfoTextInputCtx.m_pUi = Ui();
	ServerInfoTextInputCtx.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
	ServerInfoTextInputCtx.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
	ServerInfoTextInputCtx.m_ScopeHash = MakeUiScopeHash("ingame_server_info_text_inputs");
	ServerInfoTextInputCtx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();

	if(CurrentServerInfo.m_aMap[0] != '\0' && GameInfo.h >= RowGap + GameFieldRowHeight)
	{
		static CLineInputBuffered<256> s_MapNoteInput;
		static char s_aMapNoteInputMap[MAX_MAP_LENGTH] = "";
		if(str_comp(s_aMapNoteInputMap, CurrentServerInfo.m_aMap) != 0)
		{
			const char *pNote = GameClient()->m_QmMapLibrary.GetMapNote(CurrentServerInfo.m_aMap);
			s_MapNoteInput.Set(pNote ? pNote : "");
			str_copy(s_aMapNoteInputMap, CurrentServerInfo.m_aMap);
		}

		// 地图备注与上面的字段同一套行制：行高、行距、标签列宽完全一致。
		CUIRect NoteRow, NoteLabel, NoteInput;
		NextFieldRow(NoteRow);
		NoteRow.VSplitLeft(ServerInfoLabelWidth, &NoteLabel, &NoteInput);
		// 这条备注记在「地图」上（按地图名存），标签必须写清是地图备注，
		// 否则玩家会以为它锚定服务器。
		str_format(aBuf, sizeof(aBuf), "%s:", Localize("Map note"));
		DoIngameMenuLabel(PAGE_SERVER_INFO, "ingame-game-info-note", &NoteLabel, aBuf, FontSizeBody, TEXTALIGN_ML, FieldProps);
		ui_widget::SInputFieldOptions MapNoteInputOptions;
		MapNoteInputOptions.m_pPlaceholder = Localize("Map note");
		MapNoteInputOptions.m_FontSize = FontSizeBody * 0.85f;
		MapNoteInputOptions.m_Clearable = true;
		if(ui_widget::InputField(ServerInfoTextInputCtx, &s_MapNoteInput, NoteInput, MapNoteInputOptions).m_Changed)
			GameClient()->m_QmMapLibrary.SetMapNote(CurrentServerInfo.m_aMap, s_MapNoteInput.GetString());
	}

	// 收藏开关排在右列地图备注下方，与其它字段共用同一档自适应行距：
	// 标签落在标签列、开关落在值列左端，行高与其它字段同档。
	// 开关本身用**设置卡片那颗件**（`ui_widget::Toggle`）与同一条尺寸公式
	// （轨道宽 = max(2.75×正文, 行高×1.65)），所以两处开关读作同一个控件。
	if(GameInfo.h >= 2.0f * (RowGap + GameFieldRowHeight))
	{
		// 开关取**设置卡片同款控件尺寸**：轨道宽度交给公共布尔控件布局公式，
		// 高度仍按设置卡片行高，不再单独写窄一档的宽度。
		// 高度小于行高时在行内垂直居中，标签列与值列的基线不受影响。
		const float SwitchHeight = std::min(GameFieldRowHeight, ui_token::settings::ROW_HEIGHT * GameScale);
		auto DoFavoriteToggle = [&](const char *pTextId, const char *pText, const void *pId, bool Checked) {
			CUIRect Row, LabelCol, ValueCol, Switch;
			NextFieldRow(Row);
			Row.VSplitLeft(ServerInfoLabelWidth, &LabelCol, &ValueCol);
			DoIngameMenuLabel(PAGE_SERVER_INFO, pTextId, &LabelCol, pText, FontSizeBody, TEXTALIGN_ML, FieldProps);
			if(m_MenuTextPlanCollecting)
				return false;
			const CUIRect SwitchRow{ValueCol.x, Row.y + (Row.h - SwitchHeight) * 0.5f, ValueCol.w, SwitchHeight};
			// 开关轨道按同一行高反推正文字号，保持与控制行一致的 1.65 宽高比，
			// 不再用服务器信息的大号正文宽度公式把开关拉宽。
			const float ToggleBodySize = SwitchHeight * (ui_token::font::BODY / ui_token::settings::ROW_HEIGHT);
			const float SwitchWidth = std::min(SwitchRow.w, ui_widget::ResolveBooleanControlLayout(SwitchRow, false, ToggleBodySize).m_ControlRect.w);
			Switch = CUIRect{ValueCol.x, SwitchRow.y, SwitchWidth, SwitchHeight};
			bool Value = Checked;
			return ui_widget::Toggle(ServerInfoTextInputCtx, pId, &Value, Switch, true);
		};
		static int s_AddFavButton = 0;
		if(DoFavoriteToggle("ingame-server-info-favorite", Localize("Favorite server"), &s_AddFavButton, IsFavorite != TRISTATE::NONE))
		{
			if(IsFavorite != TRISTATE::NONE)
				Favorites()->Remove(CurrentServerInfo.m_aAddresses, CurrentServerInfo.m_NumAddresses);
			else
				Favorites()->Add(CurrentServerInfo.m_aAddresses, CurrentServerInfo.m_NumAddresses);
		}
		static int s_AddFavMapButton = 0;
		if(DoFavoriteToggle("ingame-server-info-favorite-map", Localize("Favorite map"), &s_AddFavMapButton, IsMapFavorite))
		{
			if(IsMapFavorite)
				GameClient()->m_QmMapLibrary.RemoveFavoriteMap(CurrentServerInfo.m_aMap);
			else
				GameClient()->m_QmMapLibrary.AddFavoriteMap(CurrentServerInfo.m_aMap);
		}
	}

	if(!m_MenuTextPlanCollecting)
		Ui()->ClipDisable();
	if(ShowTags)
	{
		CUIRect TagPanel = Layout.m_Tags;
		TagPanel.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f), IGraphics::CORNER_ALL, ui_token::server_info::CARD_RADIUS);
		TagPanel = QmServerInfoGeometry::ContentRect(TagPanel);
		if(!m_MenuTextPlanCollecting)
			m_MapTagsPanel.Render(GameClient(), TagPanel);
	}
	RenderServerInfoMotd(Layout.m_Motd);
	m_IngameServerInfoRenderActive = PreviousServerInfoRenderActive;
}

void CMenus::RenderServerInfoMotd(CUIRect Motd)
{
	const float MotdFontSize = ui_token::motd::FONT_SIZE;
	Motd.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f), IGraphics::CORNER_ALL, ui_token::server_info::CARD_RADIUS);
	Motd = QmServerInfoGeometry::ContentRect(Motd);
	const float MotdScale = QmServerInfoGeometry::FitScale(Motd, ui_token::motd::DESIGN_WIDTH, ui_token::motd::DESIGN_HEIGHT);

	CUIRect MotdHeader;
	SLabelProperties HeaderProps;
	HeaderProps.m_MinimumFontSize = 0.1f;
	const float MotdTitleSize = ui_token::server_info::TITLE_SIZE * MotdScale;
	Motd.HSplitTop(MotdTitleSize, &MotdHeader, &Motd);
	Motd.HSplitTop(ui_token::motd::TITLE_GAP * MotdScale, nullptr, &Motd);
	DoIngameMenuTitleLabel(PAGE_SERVER_INFO, "ingame-server-info-motd-title", &MotdHeader, Localize("MOTD"), MotdTitleSize, TEXTALIGN_ML, HeaderProps);

	if(m_MenuTextPlanCollecting)
		return;

	RequestIngameMotdParagraphCache(Motd, MotdFontSize);
	if(!GameClient()->m_Motd.ServerMotd()[0])
		return;

	Ui()->ClipEnable(&Motd);
	const bool RenderedMotdParagraph = RenderIngameMotdParagraph(Motd);
	Ui()->ClipDisable();
	if(!RenderedMotdParagraph && QmPerfEnabled())
	{
		char aPayload[160];
		str_format(aPayload, sizeof(aPayload), "event=text_runtime_budget page=game operation=ingame_server_info frame=%" PRIu64 " server_info_not_ready=1", (uint64_t)Client()->PerfFrame());
		QmPerfLogPayload("perf/text", aPayload, Client(), "game");
	}
}

void CMenus::RenderUnfinishedMaps(CUIRect MainView)
{
	AddMenuHitRegion(MainView);
	MainView.Draw(ms_ColorTabbarActive, MenuShellCorners(), 10.0f);
	MainView.Margin(10.0f, &MainView);

	CUIRect Row, Label, Button;
	MainView.HSplitTop(24.0f, &Row, &MainView);
	DoIngameMenuTitleLabel(PAGE_CALLVOTE, "ingame-unfinished-maps-title", &Row, Localize("Unfinished maps"), 18.0f, TEXTALIGN_ML);

	MainView.HSplitTop(6.0f, nullptr, &MainView);
	MainView.HSplitTop(18.0f, &Row, &MainView);
	DoIngameMenuLabel(PAGE_CALLVOTE, "ingame-unfinished-description-player-mode", &Row, Localize("Calculate unfinished maps for player in certain mode"), 14.0f, TEXTALIGN_ML);
	MainView.HSplitTop(18.0f, &Row, &MainView);
	DoIngameMenuLabel(PAGE_CALLVOTE, "ingame-unfinished-description-random-pick", &Row, Localize("And pick one randomly"), 14.0f, TEXTALIGN_ML);

	MainView.HSplitTop(10.0f, nullptr, &MainView);
	MainView.HSplitTop(24.0f, &Row, &MainView);
	Row.VSplitLeft(90.0f, &Label, &Row);
	DoIngameMenuLabel(PAGE_CALLVOTE, "ingame-unfinished-player-name-label", &Label, Localize("Player name:"), 14.0f, TEXTALIGN_ML);

	static char s_aPlayerName[16] = "";
	static CLineInput s_PlayerNameInput(s_aPlayerName, sizeof(s_aPlayerName));
	s_PlayerNameInput.SetEmptyText(Client()->PlayerName());
	static bool s_NameDirty = false;
	IUiContext UnfinishedMapsTextInputCtx;
	UnfinishedMapsTextInputCtx.m_pUi = Ui();
	UnfinishedMapsTextInputCtx.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
	UnfinishedMapsTextInputCtx.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
	UnfinishedMapsTextInputCtx.m_ScopeHash = MakeUiScopeHash("ingame_unfinished_maps_text_inputs");
	UnfinishedMapsTextInputCtx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
	ui_widget::SInputFieldOptions PlayerNameInputOptions;
	PlayerNameInputOptions.m_pPlaceholder = Client()->PlayerName();
	PlayerNameInputOptions.m_FontSize = 12.0f;
	PlayerNameInputOptions.m_Clearable = true;
	if(ui_widget::InputField(UnfinishedMapsTextInputCtx, &s_PlayerNameInput, Row, PlayerNameInputOptions).m_Changed)
		s_NameDirty = true;

	MainView.HSplitTop(6.0f, nullptr, &MainView);
	MainView.HSplitTop(24.0f, &Row, &MainView);
	Row.VSplitLeft(90.0f, &Label, &Row);
	DoIngameMenuLabel(PAGE_CALLVOTE, "ingame-unfinished-map-type-label", &Label, Localize("Map type:"), 14.0f, TEXTALIGN_ML);

	const char *apTypeLabels[] = {
		Localize("Simple"),
		Localize("Intermediate"),
		Localize("Advanced"),
		Localize("DDmaX Easy"),
		Localize("DDmaX Next"),
		Localize("DDmaX Pro"),
		Localize("DDmaX Nut"),
		Localize("Oldschool"),
		Localize("Solo"),
		Localize("Race"),
		Localize("Fun"),
		Localize("Event"),
		Localize("Insane"),
		Localize("Dummy"),
	};
	const char *apTypeKeys[] = {
		"Novice",
		"Moderate",
		"Brutal",
		"DDmaX Easy",
		"DDmaX Next",
		"DDmaX Pro",
		"DDmaX Nut",
		"Oldschool",
		"Solo",
		"Race",
		"Fun",
		"Event",
		"Insane",
		"Dummy",
	};
	static_assert(std::size(apTypeLabels) == std::size(apTypeKeys));
	const int NumTypes = (int)std::size(apTypeLabels);
	static int s_UnfinishedMapType = 0;
	if(s_UnfinishedMapType < 0 || s_UnfinishedMapType >= NumTypes)
		s_UnfinishedMapType = 0;

	static CUi::SDropDownState s_TypeDropDownState;
	static CScrollRegion s_TypeDropDownScrollRegion;
	s_TypeDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_TypeDropDownScrollRegion;
	const int NewType = Ui()->DoDropDown(&Row, s_UnfinishedMapType, apTypeLabels, NumTypes, s_TypeDropDownState);
	if(NewType != s_UnfinishedMapType)
	{
		s_UnfinishedMapType = NewType;
		GameClient()->m_Voting.ClearUnfinishedMapVoteChain();
	}
	const char *pSelectedTypeKey = apTypeKeys[s_UnfinishedMapType];
	const char *pSelectedTypeLabel = apTypeLabels[s_UnfinishedMapType];

	MainView.HSplitTop(6.0f, nullptr, &MainView);
	MainView.HSplitTop(20.0f, &Row, &MainView);
	static int s_UnfinishedMapAutoVote = 0;
	if(DoIngameMenuCheckBox(PAGE_CALLVOTE, "ingame-unfinished-auto-start-vote", &s_UnfinishedMapAutoVote, Localize("Auto start vote"), s_UnfinishedMapAutoVote, &Row))
	{
		s_UnfinishedMapAutoVote ^= 1;
		if(!s_UnfinishedMapAutoVote)
			GameClient()->m_Voting.ClearUnfinishedMapVoteChain();
	}

	static SUnfinishedMapsQuery s_UnfinishedQuery;
	s_UnfinishedQuery.Update();

	std::vector<const char *> vUnfinishedMaps;
	if(s_UnfinishedQuery.HasData())
	{
		const std::vector<std::string> *pUnfinished = s_UnfinishedQuery.FindType(pSelectedTypeKey);
		if(pUnfinished)
		{
			vUnfinishedMaps.reserve(pUnfinished->size());
			for(const std::string &MapName : *pUnfinished)
				vUnfinishedMaps.push_back(MapName.c_str());
		}
	}

	MainView.HSplitTop(18.0f, &Row, &MainView);
	char aCountBuf[128];
	if(s_UnfinishedQuery.IsLoading())
	{
		str_copy(aCountBuf, Localize("Unfinished map data refreshing"));
	}
	else if(!s_UnfinishedQuery.HasData())
	{
		str_copy(aCountBuf, Localize("Unfinished map data not fetched"));
	}
	else
	{
		str_format(aCountBuf, sizeof(aCountBuf), Localize("Unfinished map count: %d"), (int)vUnfinishedMaps.size());
	}
	Ui()->DoLabel(&Row, aCountBuf, 14.0f, TEXTALIGN_ML);

	MainView.HSplitTop(10.0f, nullptr, &MainView);
	MainView.HSplitTop(24.0f, &Row, &MainView);
	Row.VSplitLeft(120.0f, &Button, &Row);
	static CButtonContainer s_PickButton;
	static char s_aPickedMap[MAX_MAP_LENGTH] = "";
	static char s_aStatusText[128] = "";
	static int s_PickedCopyId = 0;
	static float s_PickedCopyTime = 0.0f;
	static CButtonContainer s_PickedFavButton;
	if(DoIngameMenuButton(PAGE_CALLVOTE, "ingame-unfinished-random-pick", &s_PickButton, Localize("Random pick"), 0, &Button))
	{
		s_aStatusText[0] = '\0';
		const char *pQueryName = s_aPlayerName[0] != '\0' ? s_aPlayerName : Client()->PlayerName();
		if(!g_Config.m_BrIndicateFinished)
		{
			str_copy(s_aStatusText, Localize("Please enable finished indicator first"));
		}
		else if(s_NameDirty || !s_UnfinishedQuery.HasData())
		{
			if(!s_UnfinishedQuery.IsLoading())
				s_UnfinishedQuery.Start(Http(), pQueryName);
			s_NameDirty = false;
			str_copy(s_aStatusText, Localize("Unfinished map data is refreshing, please try again later"));
		}
		else if(vUnfinishedMaps.empty())
		{
			str_copy(s_aStatusText, Localize("No unfinished maps available"));
			s_aPickedMap[0] = '\0';
		}
		else
		{
			int PickIndex = (int)(random_float() * vUnfinishedMaps.size());
			if(PickIndex >= (int)vUnfinishedMaps.size())
				PickIndex = (int)vUnfinishedMaps.size() - 1;
			str_copy(s_aPickedMap, vUnfinishedMaps[PickIndex]);
			s_PickedCopyTime = 0.0f;

			if(s_UnfinishedMapAutoVote)
			{
				const auto Action = GameClient()->m_Voting.StartUnfinishedMapVoteChain(s_aPickedMap, pSelectedTypeKey, pSelectedTypeLabel);
				if(Action == CVoting::EUnfinishedMapVoteAction::MAP_VOTE_SENT)
					str_copy(s_aStatusText, Localize("Vote started automatically"));
				else if(Action == CVoting::EUnfinishedMapVoteAction::TYPE_VOTE_SENT)
					str_copy(s_aStatusText, Localize("Type switch vote started automatically"));
				else
					str_copy(s_aStatusText, Localize("No corresponding vote option found"));
			}
		}
	}
	if(s_aPickedMap[0] != '\0')
	{
		MainView.HSplitTop(20.0f, &Row, &MainView);
		CUIRect RowLabel, RowFav;
		Row.VSplitRight(120.0f, &RowLabel, &RowFav);

		if(Ui()->MouseInside(&RowLabel))
		{
			Ui()->SetHotItem(&s_PickedCopyId);
			if(Ui()->MouseButtonClicked(0))
			{
				Input()->SetClipboardText(s_aPickedMap);
				s_PickedCopyTime = Client()->LocalTime();
			}
		}

		if(s_PickedCopyTime > 0.0f && Client()->LocalTime() - s_PickedCopyTime < 1.5f)
		{
			TextRender()->TextColor(0.0f, 1.0f, 0.0f, 1.0f);
			Ui()->DoLabel(&RowLabel, Localize("Copied"), 14.0f, TEXTALIGN_ML);
		}
		else
		{
			char aResultBuf[128];
			str_format(aResultBuf, sizeof(aResultBuf), Localize("Pick result: %s"), s_aPickedMap);
			Ui()->DoLabel(&RowLabel, aResultBuf, 14.0f, TEXTALIGN_ML);
		}
		TextRender()->TextColor(TextRender()->DefaultTextColor());

		if(Ui()->HotItem() == &s_PickedCopyId)
			GameClient()->m_Tooltips.DoToolTip(&s_PickedCopyId, &RowLabel, Localize("Click to copy map name"));

		const bool IsFavorite = GameClient()->m_QmMapLibrary.IsFavoriteMap(s_aPickedMap);
		if(DoIngameMenuCheckBox(PAGE_CALLVOTE, "ingame-unfinished-favorite-map", &s_PickedFavButton, Localize("Favorite map"), IsFavorite, &RowFav))
		{
			if(IsFavorite)
				GameClient()->m_QmMapLibrary.RemoveFavoriteMap(s_aPickedMap);
			else
				GameClient()->m_QmMapLibrary.AddFavoriteMap(s_aPickedMap);
		}
	}

	if(s_aStatusText[0] != '\0')
	{
		MainView.HSplitTop(18.0f, &Row, &MainView);
		Ui()->DoLabel(&Row, s_aStatusText, 14.0f, TEXTALIGN_ML);
	}
}

void CMenus::RenderInGameNetwork(CUIRect MainView)
{
	const SQmBrowserNavigationLayout NetworkLayout = QmBrowserNavigationLayout(MainView, MENU_MENUBAR_CAPSULE_ROW_HEIGHT_NEW);
	const CUIRect TabBar = NetworkLayout.m_TabBar;
	MainView = NetworkLayout.m_Content;
	AddMenuHitRegion(TabBar);
	AddMenuHitRegion(NetworkLayout.m_Gap);

	int NewPage = g_Config.m_UiPage;

	// 新 UI：服务器导航栏是滑块式胶囊导航（与主菜单服务器列表顶部导航同款）：
	// 槽位先全部收集，再画胶囊容器与滑块，最后画图标 —— 滑块必须压在图标之下。
	static CButtonContainer s_aServerTabButtons[4 + (size_t)PAGE_FAVORITE_COMMUNITY_5 - PAGE_FAVORITE_COMMUNITY_1 + 1];
	struct SServerTab
	{
		int m_Page;
		EQmIcon m_Icon;
		const char *m_pIcon;
		const CCommunityIcon *m_pCommunityIcon;
		const char *m_pTooltip;
		float m_AppearStrength;
	};
	SServerTab aServerTabs[std::size(s_aServerTabButtons)] = {};
	CUIRect aServerTabSlots[std::size(s_aServerTabButtons)];
	int NumServerTabs = 0;
	int ActiveServerTab = -1;
	auto AddServerTab = [&](int Page, EQmIcon Icon, const char *pIcon, const CCommunityIcon *pCommunityIcon, const char *pTooltip, float AppearStrength, const CUIRect &Slot) {
		aServerTabs[NumServerTabs] = {Page, Icon, pIcon, pCommunityIcon, pTooltip, AppearStrength};
		aServerTabSlots[NumServerTabs] = Slot;
		if(g_Config.m_UiPage == Page)
			ActiveServerTab = NumServerTabs;
		++NumServerTabs;
	};

	const float ServerTabWidth = 58.0f * MENU_MENUBAR_CONTENT_SCALE_NEW;
	const float ServerTabGap = 4.0f;
	CUIRect TabsRemainder = TabBar;
	{
		const int aFixedPages[] = {PAGE_INTERNET, PAGE_LAN, PAGE_FAVORITES, PAGE_FAVORITE_MAPS};
		const EQmIcon aFixedIcons[] = {EQmIcon::EARTH_AMERICAS, EQmIcon::NETWORK_WIRED, EQmIcon::STAR, EQmIcon::BOOKMARK};
		const char *const apFixedIcons[] = {FONT_ICON_EARTH_AMERICAS, FONT_ICON_NETWORK_WIRED, FONT_ICON_STAR, FONT_ICON_BOOKMARK};
		const char *const apFixedTooltips[] = {Localize("Internet"), Localize("LAN"), Localize("Favorites"), Localize("Favorite map")};
		for(size_t Fixed = 0; Fixed < std::size(aFixedPages); ++Fixed)
		{
			if(NumServerTabs > 0)
				TabsRemainder.VSplitLeft(ServerTabGap, nullptr, &TabsRemainder);
			CUIRect Slot;
			TabsRemainder.VSplitLeft(ServerTabWidth, &Slot, &TabsRemainder);
			AddServerTab(aFixedPages[Fixed], aFixedIcons[Fixed], apFixedIcons[Fixed], nullptr, apFixedTooltips[Fixed], 1.0f, Slot);
		}
	}

	// 收藏社区页签带出现动画（与主菜单的社区页签一致）。
	static const uint64_t s_FavoriteCommunityAppearScopeHash = static_cast<uint64_t>(str_quickhash("menu_ingame_favorite_community_tab_appear"));
	CUiV2AnimationRuntime &AnimRuntime = GameClient()->UiRuntimeV2()->AnimRuntime();
	CUiV2Tree &Tree = GameClient()->UiRuntimeV2()->Tree();
	SUiAnimTransition AppearTransition;
	AppearTransition.m_DurationSec = 0.18f;
	AppearTransition.m_Easing = EEasing::EASE_OUT;
	// FavoriteCommunities() 按值返回，页签、翻页边界和键盘切换共用同一份快照。
	const std::vector<const CCommunity *> vpFavoriteCommunities = ServerBrowser()->FavoriteCommunities();
	for(const CCommunity *pCommunity : vpFavoriteCommunities)
	{
		if((size_t)NumServerTabs >= std::size(s_aServerTabButtons))
			break;
		if(TabsRemainder.w < ServerTabWidth + ServerTabGap)
			break;
		TabsRemainder.VSplitLeft(ServerTabGap, nullptr, &TabsRemainder);
		CUIRect Slot;
		TabsRemainder.VSplitLeft(ServerTabWidth, &Slot, &TabsRemainder);

		const uint64_t NodeKey = BuildUiAnimNodeKey(s_FavoriteCommunityAppearScopeHash, static_cast<uint64_t>(str_quickhash(pCommunity->Id())));
		const SUiPresenceResult Presence = Tree.ResolvePresence(AnimRuntime, NodeKey, true, AppearTransition);
		const float AppearStrength = std::clamp(Presence.m_Alpha, 0.0f, 1.0f);
		const float RevealWidth = std::max(2.0f, Slot.w * AppearStrength);
		Slot.x += (Slot.w - RevealWidth) * 0.5f;
		Slot.w = RevealWidth;

		const int Page = PAGE_FAVORITE_COMMUNITY_1 + (NumServerTabs - 4);
		AddServerTab(Page, EQmIcon::ELLIPSIS, FONT_ICON_ELLIPSIS, m_CommunityIcons.Find(pCommunity->Id()), pCommunity->Name(), AppearStrength, Slot);
	}

	const IUiContext TabBarCtx = TabBarUiContext();
	const int PressedServerTab = ui_widget::CapsuleTabBarPressedIndex(TabBarCtx, aServerTabSlots, NumServerTabs);
	if(PressedServerTab >= 0)
		NewPage = aServerTabs[PressedServerTab].m_Page;

	// 键盘左右键循环切换服务器页签。
	int MaxPage = PAGE_FAVORITES + vpFavoriteCommunities.size();
	if(
		!Ui()->IsPopupOpen() &&
		CLineInput::GetActiveInput() == nullptr &&
		((g_Config.m_UiPage >= PAGE_INTERNET && g_Config.m_UiPage <= MaxPage) || g_Config.m_UiPage == PAGE_FAVORITE_MAPS) &&
		((m_MenuPage >= PAGE_INTERNET && m_MenuPage <= PAGE_FAVORITE_COMMUNITY_5) || m_MenuPage == PAGE_FAVORITE_MAPS))
	{
		if(Input()->KeyPress(KEY_RIGHT))
		{
			if(g_Config.m_UiPage == PAGE_FAVORITES)
			{
				NewPage = PAGE_FAVORITE_MAPS;
			}
			else if(g_Config.m_UiPage == PAGE_FAVORITE_MAPS)
			{
				NewPage = vpFavoriteCommunities.empty() ? PAGE_INTERNET : PAGE_FAVORITE_COMMUNITY_1;
			}
			else
			{
				NewPage = g_Config.m_UiPage + 1;
			}
			if(NewPage > MaxPage && NewPage != PAGE_FAVORITE_MAPS)
				NewPage = PAGE_INTERNET;
		}
		if(Input()->KeyPress(KEY_LEFT))
		{
			if(g_Config.m_UiPage == PAGE_FAVORITE_MAPS)
			{
				NewPage = PAGE_FAVORITES;
			}
			else if(!vpFavoriteCommunities.empty() && g_Config.m_UiPage == PAGE_FAVORITE_COMMUNITY_1)
			{
				NewPage = PAGE_FAVORITE_MAPS;
			}
			else
			{
				NewPage = g_Config.m_UiPage - 1;
			}
			if(NewPage < PAGE_INTERNET)
				NewPage = vpFavoriteCommunities.empty() ? PAGE_FAVORITE_MAPS : MaxPage;
		}
	}

	ActiveServerTab = -1;
	for(int TabIndex = 0; TabIndex < NumServerTabs; ++TabIndex)
		if(aServerTabs[TabIndex].m_Page == NewPage)
			ActiveServerTab = TabIndex;
	ui_widget::CapsuleTabBarChrome(TabBarCtx, MakeUiScopeHash("menubar_capsule_ingame_server_tabs"), aServerTabSlots, NumServerTabs, ActiveServerTab, MenuCapsuleTabBarStyle());

	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
	for(int TabIndex = 0; TabIndex < NumServerTabs; ++TabIndex)
	{
		const SServerTab &Tab = aServerTabs[TabIndex];
		const CUIRect &Slot = aServerTabSlots[TabIndex];
		const bool TabActive = NewPage == Tab.m_Page;
		ColorRGBA InactiveColor = QmMenuTabDefaultColor();
		ColorRGBA ActiveColor = QmMenuTabActiveColor();
		ColorRGBA HoverColor = QmMenuMenubarHoverColor();
		InactiveColor.a *= Tab.m_AppearStrength;
		ActiveColor.a *= Tab.m_AppearStrength;
		HoverColor.a *= Tab.m_AppearStrength;
		DoMenuTabV2_QmIcon(&s_aServerTabButtons[TabIndex], Tab.m_Icon, Tab.m_pIcon, TabActive, &Slot, IGraphics::CORNER_ALL, &InactiveColor, &ActiveColor, &HoverColor, Tab.m_pCommunityIcon, nullptr, MENU_MENUBAR_CONTENT_SCALE_NEW, true);
		GameClient()->m_Tooltips.DoToolTip(&s_aServerTabButtons[TabIndex], &Slot, Tab.m_pTooltip);
	}
	TextRender()->SetRenderFlags(0);
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
	// 统计数据和收藏地图共用服务器导航；在统计子页点任一服务器页签（包括当前
	// 收藏地图页签）都要回到服务器列表，否则会停在统计页看起来像没响应。
	if(PressedServerTab >= 0 || NewPage != g_Config.m_UiPage)
		SetMenuPage(NewPage);

	if(QmBrowserWorkspace::ResolveIngameContent(m_MenuPage, PAGE_STATS) == QmBrowserWorkspace::EIngameContent::STATISTICS)
		RenderStatistics(MainView);
	else
		RenderServerbrowser(MainView, false); // 服务器列表、状态栏与工具箱，不叠加整页背景。
}
class CMenus::CGhostListLoadJob final : public IJob
{
	IStorage *m_pStorage;
	const int m_StorageType;
	const std::string m_Directory;
	const std::string m_Map;
	const SHA256_DIGEST m_MapSha;
	const unsigned m_MapCrc;
	const std::string m_PlayerName;
	CGhostLoader m_Loader;

	static int ReadEntry(const CFsFileInfo *pInfo, int IsDir, int StorageType, void *pUser)
	{
		auto &Job = *static_cast<CGhostListLoadJob *>(pUser);
		if(Job.State() == STATE_ABORTED)
			return 1;
		if(!IsDir && (!str_endswith(pInfo->m_pName, ".gho") || !str_startswith(pInfo->m_pName, Job.m_Map.c_str())))
			return 0;

		CGhostItem Row;
		str_format(Row.m_aFilename, sizeof(Row.m_aFilename), "%s/%s", Job.m_Directory.c_str(), pInfo->m_pName);
		Row.m_Date = pInfo->m_TimeModified;
		Row.m_PracticeGroup = IsDir != 0;
		char aTrack[IO_MAX_PATH_LENGTH];
		if(IsDir)
		{
			char aEvents[IO_MAX_PATH_LENGTH];
			str_format(aEvents, sizeof(aEvents), "%s/events.qmevt", Row.m_aFilename);
			if(!Job.m_pStorage->FileExists(aEvents, Job.m_StorageType))
				return 0;
			str_format(aTrack, sizeof(aTrack), "%s/track0.gho", Row.m_aFilename);
		}
		else
			str_copy(aTrack, Row.m_aFilename);

		CGhostInfo Info;
		if(Job.m_Loader.GetGhostInfo(aTrack, &Info, Job.m_Map.c_str(), Job.m_MapSha, Job.m_MapCrc) && Info.m_Time > 0)
		{
			str_copy(Row.m_aPlayer, Info.m_aOwner);
			Row.m_Time = Info.m_Time;
			Job.m_vRows.push_back(Row);
		}
		return 0;
	}

	void Run() override
	{
		m_Loader.Init(m_pStorage);
		m_pStorage->ListDirectoryInfo(m_StorageType, m_Directory.c_str(), ReadEntry, this);
		const CGhostItem *pBest = nullptr;
		for(const CGhostItem &Row : m_vRows)
			if(!Row.m_PracticeGroup && Row.m_aPlayer == m_PlayerName && (!pBest || Row < *pBest))
				pBest = &Row;
		if(pBest && State() != STATE_ABORTED)
			m_BestReady = CGhost::ReadTrack(m_Loader, pBest->m_aFilename, m_Map.c_str(), m_MapSha, m_MapCrc, m_BestTrack);
	}

public:
	std::vector<CGhostItem> m_vRows;
	CGhost::CGhostItem m_BestTrack;
	bool m_BestReady = false;

	CGhostListLoadJob(IStorage *pStorage, int StorageType, std::string Directory, const char *pMap, SHA256_DIGEST MapSha, unsigned MapCrc, const char *pPlayerName) :
		m_pStorage(pStorage),
		m_StorageType(StorageType),
		m_Directory(std::move(Directory)),
		m_Map(pMap),
		m_MapSha(MapSha),
		m_MapCrc(MapCrc),
		m_PlayerName(pPlayerName)
	{
		Abortable(true);
	}
};

void CMenus::CancelGhostlistLoad()
{
	if(m_pGhostListLoadJob)
		m_pGhostListLoadJob->Abort();
	m_pGhostListLoadJob.reset();
}

void CMenus::GhostlistPopulate()
{
	CancelGhostlistLoad();
	const std::string GhostDir = GameClient()->m_Ghost.GetGhostDir();
	if(GhostDir.empty())
		return;
	try
	{
		auto pJob = std::make_shared<CGhostListLoadJob>(Storage(), GameClient()->m_Ghost.GetGhostDirStorageType(), GhostDir,
			Client()->GetCurrentMap(), GameClient()->Map()->Sha256(), GameClient()->Map()->Crc(), Client()->PlayerName());
		if(Engine()->TryAddJob(pJob))
			m_pGhostListLoadJob = std::move(pJob);
	}
	catch(const std::bad_alloc &)
	{
		log_error("ghost", "could not allocate ghost list loading job");
	}
}

void CMenus::PollGhostlist()
{
	if(!m_pGhostListLoadJob)
		return;
	if(Client()->State() == IClient::STATE_OFFLINE)
	{
		CancelGhostlistLoad();
		return;
	}
	if(!m_pGhostListLoadJob->Done())
		return;
	auto pJob = std::move(m_pGhostListLoadJob);
	if(pJob->State() != IJob::STATE_DONE)
		return;

	// 扫描期间玩家还能启用影子或保存新的个人纪录。
	auto &Ghost = GameClient()->m_Ghost;
	for(const CGhostItem &Previous : m_vGhosts)
	{
		if(!Previous.HasFile() || !Ghost.IsSlotLoadedWith(Previous.m_Slot, Previous.m_aFilename))
			continue;
		const auto It = std::find_if(pJob->m_vRows.begin(), pJob->m_vRows.end(), [&](const auto &Row) { return str_comp(Row.m_aFilename, Previous.m_aFilename) == 0; });
		if(It != pJob->m_vRows.end())
			It->m_Slot = Previous.m_Slot;
		else
			pJob->m_vRows.push_back(Previous);
	}
	m_vGhosts = std::move(pJob->m_vRows);
	Ghost.RestoreUnsavedBest(m_vGhosts);
	SortGhostlist();

	CGhostItem *pOwnGhost = nullptr;
	for(auto &Row : m_vGhosts)
	{
		Row.m_Own = false;
		if(!Row.m_PracticeGroup && str_comp(Row.m_aPlayer, Client()->PlayerName()) == 0 && (!pOwnGhost || Row < *pOwnGhost))
			pOwnGhost = &Row;
	}
	if(pOwnGhost)
	{
		pOwnGhost->m_Own = true;
		if(pOwnGhost->m_Slot < 0 && pJob->m_BestReady && str_comp(pOwnGhost->m_aFilename, pJob->m_BestTrack.m_aFilename) == 0)
			pOwnGhost->m_Slot = Ghost.PublishTrack(pJob->m_BestTrack);
	}
}

CMenus::CGhostItem *CMenus::GetOwnGhost()
{
	for(auto &Ghost : m_vGhosts)
		if(Ghost.m_Own)
			return &Ghost;
	return nullptr;
}

static bool GhostRowLess(const CMenus::CGhostItem &Left, const CMenus::CGhostItem &Right)
{
	if(g_Config.m_GhSort == CMenus::GHOST_SORT_NAME)
	{
		const int Order = str_comp(Left.m_aPlayer, Right.m_aPlayer);
		return g_Config.m_GhSortOrder ? Order > 0 : Order < 0;
	}
	if(g_Config.m_GhSort == CMenus::GHOST_SORT_DATE)
		return g_Config.m_GhSortOrder ? Left.m_Date > Right.m_Date : Left.m_Date < Right.m_Date;
	return g_Config.m_GhSort == CMenus::GHOST_SORT_TIME && g_Config.m_GhSortOrder ? Left.m_Time > Right.m_Time : Left.m_Time < Right.m_Time;
}

bool CMenus::UpdateOwnGhost(CGhostItem Item)
{
	return ghost_run::PublishRow(m_vGhosts, Item, g_Config.m_ClRaceGhostSaveBest, GhostRowLess, [&](const CGhostItem &Old) {
		if(str_comp(Old.m_aFilename, Item.m_aFilename) != 0)
			Storage()->RemoveFile(Old.m_aFilename, fs_is_relative_path(Old.m_aFilename) ? IStorage::TYPE_SAVE : IStorage::TYPE_ABSOLUTE);
	});
}

void CMenus::DeleteGhostItem(int Index)
{
	if(m_vGhosts[Index].HasFile())
		Storage()->RemoveFile(m_vGhosts[Index].m_aFilename, fs_is_relative_path(m_vGhosts[Index].m_aFilename) ? IStorage::TYPE_SAVE : IStorage::TYPE_ABSOLUTE);
	m_vGhosts.erase(m_vGhosts.begin() + Index);
}

void CMenus::SortGhostlist()
{
	if(g_Config.m_GhSort != GHOST_SORT_NONE)
		std::stable_sort(m_vGhosts.begin(), m_vGhosts.end(), GhostRowLess);
}

// 游戏内菜单底部动作栏的按钮排布：宽度由文案宽度 + token 内边距推导，
// 窄窗口下收敛到剩余宽度；影子页与 Rank 1 页共用同一份公式。
CUIRect CMenus::NextIngameActionButton(CUIRect &Row, const char *pText, bool FromRight) const
{
	const float BodySize = ui_token::font::BODY;
	const float DesiredWidth = TextRender()->TextWidth(BodySize, pText) + 2.0f * ui_token::control::PadX(BodySize) + ui_token::spacing::SM;
	const float Width = std::clamp(DesiredWidth, 0.0f, Row.w);
	CUIRect Button;
	if(FromRight)
		Row.VSplitRight(Width, &Row, &Button);
	else
		Row.VSplitLeft(Width, &Button, &Row);
	if(Row.w > ui_token::spacing::XS)
	{
		if(FromRight)
			Row.VSplitRight(ui_token::spacing::XS, &Row, nullptr);
		else
			Row.VSplitLeft(ui_token::spacing::XS, nullptr, &Row);
	}
	return Button;
}

void CMenus::RenderGhost(CUIRect MainView)
{
	// render background
	AddMenuHitRegion(MainView);
	MainView.Draw(ms_ColorTabbarActive, MenuShellCorners(), 10.0f);

	MainView.HSplitTop(10.0f, nullptr, &MainView);
	MainView.HSplitBottom(5.0f, &MainView, nullptr);
	MainView.VSplitLeft(5.0f, nullptr, &MainView);
	MainView.VSplitRight(5.0f, &MainView, nullptr);

	CUIRect Headers, Status;
	CUIRect View = MainView;

	static int s_SelectedIndex = 0;

	// 顶部工具栏：搜索框 + 圆形刷新 + 圆形目录，与 Rank 1 页面同一套排布。
	static CButtonContainer s_ReloadButton;
	static CButtonContainer s_DirectoryButton;
	ui_widget::SListToolbarOptions ToolbarOptions;
	ToolbarOptions.m_pPlaceholder = Localize("Search ghosts");
	ToolbarOptions.m_pRefreshButton = &s_ReloadButton;
	ToolbarOptions.m_pFolderButton = &s_DirectoryButton;
	const ui_widget::SListToolbarResult Toolbar = ui_widget::ListToolbar(ui_widget::ControlContext(Ui()), &m_GhostSearchInput, View, ToolbarOptions);
	if(Toolbar.m_SearchChanged)
		s_SelectedIndex = -1;
	if(Toolbar.m_RefreshPressed || Input()->KeyPress(KEY_F5) || (Input()->KeyPress(KEY_R) && Input()->ModifierIsPressed()))
	{
		GameClient()->m_Ghost.UnloadAll();
		GameClient()->m_RankGhost.OnGhostsUnloaded();
		for(CGhostItem &Ghost : m_vGhosts)
			Ghost.m_Slot = -1;
		GhostlistPopulate();
	}
	GameClient()->m_Tooltips.DoToolTip(&s_ReloadButton, &Toolbar.m_Layout.m_RefreshRect, Localize("Reload"));
	if(Toolbar.m_FolderPressed)
	{
		const std::string GhostDir = GameClient()->m_Ghost.GetGhostDir();
		char aBuf[IO_MAX_PATH_LENGTH];
		const int StorageType = fs_is_relative_path(GhostDir.c_str()) ? IStorage::TYPE_SAVE : IStorage::TYPE_ABSOLUTE;
		Storage()->GetCompletePath(StorageType, GhostDir.c_str(), aBuf, sizeof(aBuf));
		Storage()->CreateFolder(GhostDir.c_str(), StorageType);
		Client()->ViewFile(aBuf);
	}
	GameClient()->m_Tooltips.DoToolTip(&s_DirectoryButton, &Toolbar.m_Layout.m_FolderRect, Localize("Ghosts directory"));

	View.HSplitTop(17.0f, &Headers, &View);
	View.HSplitBottom(ui_token::font::BODY + 2.0f * ui_token::spacing::SM, &View, &Status);

	// 胶囊行先开：行距、行内内退、胶囊圆角和覆盖式滚动条一次给齐；表头让位要用
	// RowReserveWidth()，它由 token 直接算，不依赖上一帧解析出的滚动条宽度。
	static CListBox s_ListBox;
	s_ListBox.SetCapsuleRows(ui_token::font::BODY);

	// 列表容器圆角按容器长宽推导（与 Rank 1 页同一档），表头与状态栏共用。
	const float ContainerRadius = ui_token::list::ContainerRadius(View.w, MainView.h);

	// split of the scrollbar
	Headers.Draw(ColorRGBA(1, 1, 1, 0.25f), IGraphics::CORNER_T, ContainerRadius);
	// 表头与行同一套列预算：右侧让出滚动条那一列，左侧让一档内退，行内列沿用表头列矩形。
	// 17px 的行比标准行矮、列又多，左右各让 9 再让右 16 会把窄窗口下的列再挤掉 6px，
	// 所以这一档收敛到 min(RowInsetX(12), 6) = 6；行胶囊名义内容内退仍由组件按 9 给，
	// 差出的 3px 落在胶囊端帽里，不挪动任何列边界。
	const float RowInsetX = std::min(ui_token::list::RowInsetX(ui_token::font::BODY), 6.0f);
	Headers.VSplitRight(s_ListBox.RowReserveWidth(), &Headers, nullptr);
	Headers.VMargin(RowInsetX, &Headers);

	class CColumn
	{
	public:
		const char *m_pCaption;
		int m_Id;
		int m_Sort;
		float m_Width;
		CUIRect m_Rect;
	};

	enum
	{
		COL_ACTIVE = 0,
		COL_NAME,
		COL_TIME,
		COL_DATE,
	};

	static CColumn s_aCols[] = {
		{"", -1, GHOST_SORT_NONE, 2.0f, {0}},
		{"", COL_ACTIVE, GHOST_SORT_NONE, 30.0f, {0}},
		{Localizable("Name"), COL_NAME, GHOST_SORT_NAME, 200.0f, {0}},
		{Localizable("Time"), COL_TIME, GHOST_SORT_TIME, 90.0f, {0}},
		{Localizable("Date"), COL_DATE, GHOST_SORT_DATE, 150.0f, {0}},
	};

	int NumCols = std::size(s_aCols);

	// do layout
	for(int i = 0; i < NumCols; i++)
	{
		Headers.VSplitLeft(s_aCols[i].m_Width, &s_aCols[i].m_Rect, &Headers);

		if(i + 1 < NumCols)
			Headers.VSplitLeft(2, nullptr, &Headers);
	}

	// do headers：升序/降序各给一档高亮，箭头由 DoButton_GridHeader 统一绘制。
	for(const auto &Col : s_aCols)
	{
		const int Checked = Col.m_Sort != GHOST_SORT_NONE && g_Config.m_GhSort == Col.m_Sort ? (g_Config.m_GhSortOrder ? 2 : 1) : 0;
		if(DoButton_GridHeader(&Col.m_Id, Localize(Col.m_pCaption), Checked, &Col.m_Rect, g_Config.m_GhSortOrder != 0))
		{
			if(Col.m_Sort != GHOST_SORT_NONE)
			{
				if(g_Config.m_GhSort == Col.m_Sort)
					g_Config.m_GhSortOrder ^= 1;
				else
					g_Config.m_GhSortOrder = 0;
				g_Config.m_GhSort = Col.m_Sort;

				SortGhostlist();
			}
		}
	}

	View.Draw(ColorRGBA(0, 0, 0, 0.15f), 0, 0);

	// 搜索只过滤展示，不改变 m_vGhosts：激活/删除仍按底层索引操作。
	// 批量激活的完成度按全部条目统计，不受过滤影响。
	const char *pQuery = m_GhostSearchInput.GetString();
	const bool Filtering = pQuery[0] != '\0';
	static std::vector<int> s_vVisibleIndices;
	s_vVisibleIndices.clear();
	const int NumTotalGhosts = (int)m_vGhosts.size();
	int NumFailed = 0;
	int NumActivated = 0;
	// 练习组不走普通影子的槽位，不能参与“全部激活”的完成度判断。
	int NumPracticeGroups = 0;
	for(int i = 0; i < NumTotalGhosts; i++)
	{
		const CGhostItem &Ghost = m_vGhosts[i];
		if(Ghost.m_Failed)
			NumFailed++;
		if(Ghost.m_PracticeGroup)
			NumPracticeGroups++;
		if(Ghost.Active())
			NumActivated++;
		if(!Filtering || str_utf8_find_nocase(Ghost.m_aPlayer, pQuery) != nullptr)
			s_vVisibleIndices.push_back(i);
	}
	const int NumGhosts = (int)s_vVisibleIndices.size();
	if(NumGhosts == 0)
		s_SelectedIndex = -1;
	else if(s_SelectedIndex < 0 || s_SelectedIndex >= NumGhosts)
		s_SelectedIndex = 0;

	// 行距只留半档；视口按可用高度收敛到整数行（边界落在行缝里，首/末行不会被裁成
	// 半个胶囊）。底板由调用方画满，行数固定取这个值即可，不随条目数收高度。
	const int ListVisibleRows = std::max(1, (int)((std::max(0.0f, View.h) + ui_token::list::ROW_SPACING) / (17.0f + ui_token::list::ROW_SPACING)));
	s_ListBox.DoAutoSpacing(ui_token::list::ROW_SPACING);
	s_ListBox.SetVisibleRowRange(ListVisibleRows, ListVisibleRows);
	s_ListBox.DoStart(17.0f, NumGhosts, 1, 3, s_SelectedIndex, &View, false);

	for(int i = 0; i < NumGhosts; i++)
	{
		const CGhostItem *pGhost = &m_vGhosts[s_vVisibleIndices[i]];
		const CListboxItem Item = s_ListBox.DoNextItem(pGhost);

		if(!Item.m_Visible)
			continue;

		ColorRGBA Color = ColorRGBA(1.0f, 1.0f, 1.0f);
		if(pGhost->m_Own)
			Color = color_cast<ColorRGBA>(ColorHSLA(0.33f, 1.0f, 0.75f));
		else if(pGhost->m_RankGhost)
			Color = color_cast<ColorRGBA>(ColorHSLA(0.12f, 1.0f, 0.7f)); // 官方 rank 影子用金色区分
		else if(pGhost->m_PracticeGroup)
			Color = color_cast<ColorRGBA>(ColorHSLA(0.52f, 1.0f, 0.75f)); // 练习线路组用青色区分

		if(pGhost->m_Failed)
			Color = ColorRGBA(0.6f, 0.6f, 0.6f, 1.0f);

		TextRender()->TextColor(Color.WithAlpha(pGhost->HasFile() ? 1.0f : 0.5f));

		for(int c = 0; c < NumCols; c++)
		{
			CUIRect Button;
			// 列位置沿用表头列矩形（x/w 是同一份列预算）；纵向取行内容矩形。
			Button.x = s_aCols[c].m_Rect.x;
			Button.y = Item.m_ContentRect.y;
			Button.h = Item.m_ContentRect.h;
			Button.w = s_aCols[c].m_Rect.w;

			int Id = s_aCols[c].m_Id;

			if(Id == COL_ACTIVE)
			{
				if(pGhost->Active())
				{
					Graphics()->WrapClamp();
					Graphics()->TextureSet(GameClient()->m_EmoticonsSkin.m_aSpriteEmoticons[(SPRITE_OOP + 7) - SPRITE_OOP]);
					Graphics()->QuadsBegin();
					IGraphics::CQuadItem QuadItem(Button.x + Button.w / 2, Button.y + Button.h / 2, 20.0f, 20.0f);
					Graphics()->QuadsDraw(&QuadItem, 1);

					Graphics()->QuadsEnd();
					Graphics()->WrapNormal();
				}
			}
			else if(Id == COL_NAME)
			{
				SLabelProperties Props;
				Props.m_MaxWidth = Button.w;
				Props.m_EllipsisAtEnd = true;
				// QmClient: 官方 rank 影子加 [Rank] 标签，便于和玩家自己的影子区分
				if(pGhost->m_RankGhost)
				{
					char aNameBuf[MAX_NAME_LENGTH + 16];
					str_format(aNameBuf, sizeof(aNameBuf), "[Rank] %s", pGhost->m_aPlayer);
					Ui()->DoLabel(&Button, aNameBuf, ui_token::font::BODY, TEXTALIGN_ML, Props);
				}
				else if(pGhost->m_PracticeGroup)
				{
					char aNameBuf[MAX_NAME_LENGTH + 16];
					str_format(aNameBuf, sizeof(aNameBuf), "[Practice] %s", pGhost->m_aPlayer);
					Ui()->DoLabel(&Button, aNameBuf, ui_token::font::BODY, TEXTALIGN_ML, Props);
				}
				else
					Ui()->DoLabel(&Button, pGhost->m_aPlayer, ui_token::font::BODY, TEXTALIGN_ML, Props);
			}
			else if(Id == COL_TIME)
			{
				char aBuf[64];
				str_time(pGhost->m_Time / 10, TIME_HOURS_CENTISECS, aBuf, sizeof(aBuf));
				Ui()->DoLabel(&Button, aBuf, ui_token::font::BODY, TEXTALIGN_ML);
			}
			else if(Id == COL_DATE)
			{
				char aBuf[64];
				str_timestamp_ex(pGhost->m_Date, aBuf, sizeof(aBuf), FORMAT_SPACE);
				Ui()->DoLabel(&Button, aBuf, ui_token::font::BODY, TEXTALIGN_ML);
			}
		}

		TextRender()->TextColor(1.0f, 1.0f, 1.0f, 1.0f);
	}

	s_SelectedIndex = s_ListBox.DoEnd();

	// 底部动作栏：左侧批量激活，右侧当前条目动作；按钮统一胶囊样式。
	Status.Draw(ColorRGBA(1, 1, 1, 0.25f), IGraphics::CORNER_B, ContainerRadius);
	Status.Margin(ui_token::spacing::XS, &Status);
	Status.VMargin(RowInsetX, &Status);

	static CButtonContainer s_ActivateAll;
	if(NumTotalGhosts - NumFailed - NumPracticeGroups > 0)
	{
		const bool ActivateAll = ((NumTotalGhosts - NumFailed - NumPracticeGroups) != NumActivated) && GameClient()->m_Ghost.FreeSlots();
		const char *pActionText = ActivateAll ? Localize("Activate all") : Localize("Deactivate all");
		const CUIRect Button = NextIngameActionButton(Status, pActionText, false);
		if(Button.w > 0.0f && DoIngameMenuButton(PAGE_GHOST, ActivateAll ? "ingame-ghost-activate-all" : "ingame-ghost-deactivate-all", &s_ActivateAll, pActionText, 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::PILL))
		{
			if(!ActivateAll)
			{
				GameClient()->m_Ghost.UnloadAll();
				GameClient()->m_RankGhost.OnGhostsUnloaded();
				for(CGhostItem &Ghost : m_vGhosts)
					Ghost.m_Slot = -1;
			}
			else
			{
				for(int i = 0; i < NumTotalGhosts; i++)
				{
					CGhostItem *pGhost = &m_vGhosts[i];
					// 练习组走 Rank 1 查看模式，不进入普通影子的 Load 槽位。
					if(pGhost->m_PracticeGroup || pGhost->m_Failed || pGhost->m_Slot != -1 || (!pGhost->HasFile() && !GameClient()->m_Ghost.IsUnsavedBest(*pGhost)))
						continue;
					if(!GameClient()->m_Ghost.FreeSlots())
						break;

					pGhost->m_Slot = GameClient()->m_Ghost.Load(*pGhost);
					if(pGhost->m_Slot == -1)
						pGhost->m_Failed = true;
					else
						GameClient()->m_RankGhost.OnGhostLoaded(pGhost->m_aFilename, pGhost->m_Slot);
				}
			}
		}
	}

	if(s_SelectedIndex == -1 || s_SelectedIndex >= NumGhosts)
		return;

	// 选中项是可见列表下标，动作必须换算回 m_vGhosts 的底层条目。
	CGhostItem *pGhost = &m_vGhosts[s_vVisibleIndices[s_SelectedIndex]];

	CGhostItem *pOwnGhost = GetOwnGhost();
	int ReservedSlots = !pGhost->m_Own && !(pOwnGhost && pOwnGhost->Active());
	if(pGhost->m_PracticeGroup)
	{
		// 练习线路组：点 View（或双击条目）加载组内所有轨，进入 Rank 1 同款
		// demo 式查看模式——独立时间线、交互特效、虚影成员，且不会退出服务器。
		static CButtonContainer s_ViewButton;
		const CUIRect Button = NextIngameActionButton(Status, Localize("View replay"));
		if(Button.w > 0.0f && (DoIngameMenuButton(PAGE_GHOST, "ingame-ghost-view", &s_ViewButton, Localize("View replay"), 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::PILL) || s_ListBox.WasItemActivated()))
			GameClient()->m_RankGhost.ViewPracticeGroup(pGhost->m_aFilename);
	}
	else if(!pGhost->m_Failed && (pGhost->HasFile() || GameClient()->m_Ghost.IsUnsavedBest(*pGhost)) && (pGhost->Active() || GameClient()->m_Ghost.FreeSlots() > ReservedSlots))
	{
		static CButtonContainer s_GhostButton;
		const char *pText = pGhost->Active() ? Localize("Deactivate") : Localize("Activate");
		const CUIRect Button = NextIngameActionButton(Status, pText);
		if(Button.w > 0.0f && (DoIngameMenuButton(PAGE_GHOST, pGhost->Active() ? "ingame-ghost-deactivate" : "ingame-ghost-activate", &s_GhostButton, pText, 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::PILL) || s_ListBox.WasItemActivated()))
		{
			if(pGhost->Active())
			{
				GameClient()->m_Ghost.Unload(pGhost->m_Slot);
				GameClient()->m_RankGhost.OnGhostUnloaded(pGhost->m_Slot);
				pGhost->m_Slot = -1;
			}
			else
			{
				pGhost->m_Slot = GameClient()->m_Ghost.Load(*pGhost);
				if(pGhost->m_Slot == -1)
					pGhost->m_Failed = true;
				else
					GameClient()->m_RankGhost.OnGhostLoaded(pGhost->m_aFilename, pGhost->m_Slot);
			}
		}
	}

	if(!pGhost->m_PracticeGroup && !pGhost->m_RankGhost && !pGhost->Active() && pGhost->HasFile() && !pGhost->m_Failed && GameClient()->m_Ghost.FreeSlots() > ReservedSlots)
	{
		static CButtonContainer s_ViewFile;
		const CUIRect ViewButton = NextIngameActionButton(Status, Localize("View replay"));
		if(ViewButton.w > 0.0f && DoIngameMenuButton(PAGE_GHOST, "ingame-ghost-view-file", &s_ViewFile, Localize("View replay"), 0, &ViewButton, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::PILL))
		{
			GameClient()->m_RankGhost.ViewGhostFile(pGhost->m_aFilename);
			return;
		}
	}
	static CButtonContainer s_DeleteButton;
	const CUIRect DeleteButton = NextIngameActionButton(Status, Localize("Delete"));
	if(DeleteButton.w > 0.0f && DoIngameMenuButton(PAGE_GHOST, "ingame-ghost-delete", &s_DeleteButton, Localize("Delete"), 0, &DeleteButton, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::PILL))
	{
		if(pGhost->Active())
		{
			GameClient()->m_Ghost.Unload(pGhost->m_Slot);
			GameClient()->m_RankGhost.OnGhostUnloaded(pGhost->m_Slot);
		}
		if(pGhost->m_PracticeGroup)
		{
			// 组目录里是 trackN.gho + events.qmevt，逐个删；空目录留着也不会
			// 再被扫描到（缺 events.qmevt 就不算练习组）。
			char aFile[IO_MAX_PATH_LENGTH];
			for(int i = 0; i < 8; i++)
			{
				str_format(aFile, sizeof(aFile), "%s/track%d.gho", pGhost->m_aFilename, i);
				Storage()->RemoveFile(aFile, fs_is_relative_path(aFile) ? IStorage::TYPE_SAVE : IStorage::TYPE_ABSOLUTE);
			}
			str_format(aFile, sizeof(aFile), "%s/events.qmevt", pGhost->m_aFilename);
			Storage()->RemoveFile(aFile, fs_is_relative_path(aFile) ? IStorage::TYPE_SAVE : IStorage::TYPE_ABSOLUTE);
		}
		GameClient()->m_Ghost.ForgetUnsavedBest(*pGhost);
		DeleteGhostItem(s_vVisibleIndices[s_SelectedIndex]);
		s_SelectedIndex = std::min(s_SelectedIndex, (int)m_vGhosts.size() - 1);
		return;
	}

	bool Recording = GameClient()->m_Ghost.GhostRecorder()->IsRecording();
	if(!pGhost->HasFile() && !Recording && (pGhost->Active() || GameClient()->m_Ghost.IsUnsavedBest(*pGhost)))
	{
		static CButtonContainer s_SaveButton;
		const CUIRect SaveButton = NextIngameActionButton(Status, Localize("Save"));
		if(SaveButton.w > 0.0f && DoIngameMenuButton(PAGE_GHOST, "ingame-ghost-save", &s_SaveButton, Localize("Save"), 0, &SaveButton, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::PILL))
			GameClient()->m_Ghost.SaveGhost(pGhost);
	}
}

// 成绩按 时/分/秒 展示：33m36s / 1h02m03s
static void FormatRankTimeHms(float Seconds, char *pBuf, size_t BufSize)
{
	if(Seconds < 0.0f)
		Seconds = 0.0f;
	const int Total = (int)(Seconds + 0.5f);
	const int Hours = Total / 3600;
	const int Minutes = (Total % 3600) / 60;
	const int Secs = Total % 60;
	if(Hours > 0)
		str_format(pBuf, BufSize, "%dh%02dm%02ds", Hours, Minutes, Secs);
	else
		str_format(pBuf, BufSize, "%dm%02ds", Minutes, Secs);
}

// 地图回放与 Rank 1 共用列表骨架，但数据源分别是同图前五名回放与 Rank 1 官方回放。
void CMenus::RenderReplayPage(CUIRect MainView, bool MapReplays)
{
	const int Page = MapReplays ? PAGE_MAP_REPLAYS : PAGE_RANK_DEMO;
	const int ReplayPageIndex = MapReplays ? 1 : 0;
	// 播放回放确认的结果：确认后按记下的 demo 路径播放。
	if(s_RankDemoPlayPending)
	{
		if(s_RankDemoPlayConfirm.m_Result == CUi::SConfirmPopupContext::CONFIRMED)
		{
			s_RankDemoPlayPending = false;
			PopupConfirmRankDemoPlay();
			if(Client()->State() != IClient::STATE_ONLINE)
				return;
		}
		else if(s_RankDemoPlayConfirm.m_Result == CUi::SConfirmPopupContext::CANCELED || !Ui()->IsPopupOpen(&s_RankDemoPlayConfirm))
			s_RankDemoPlayPending = false;
	}

	AddMenuHitRegion(MainView);
	MainView.Draw(ms_ColorTabbarActive, MenuShellCorners(), 10.0f);

	MainView.HSplitTop(10.0f, nullptr, &MainView);
	MainView.HSplitBottom(5.0f, &MainView, nullptr);
	MainView.VSplitLeft(5.0f, nullptr, &MainView);
	MainView.VSplitRight(5.0f, &MainView, nullptr);

	auto &RankGhost = GameClient()->m_RankGhost;
	RankGhost.EnsureManifest();

	CUIRect Headers, Status;
	CUIRect View = MainView;

	// 两个回放页签各自保留搜索框、排序、选区和列表滚动状态，切页不串页。
	CLineInputBuffered<64> &SearchInput = m_aReplaySearchInput[ReplayPageIndex];
	static qmclient::rank_demo::SListSelection s_aSelections[2];
	qmclient::rank_demo::SListSelection &s_Selection = s_aSelections[ReplayPageIndex];
	static CButtonContainer s_aRefreshButtons[2];
	static CButtonContainer s_aDirectoryButtons[2];
	CButtonContainer &RefreshButton = s_aRefreshButtons[ReplayPageIndex];
	CButtonContainer &DirectoryButton = s_aDirectoryButtons[ReplayPageIndex];
	ui_widget::SListToolbarOptions ToolbarOptions;
	ToolbarOptions.m_pPlaceholder = MapReplays ? Localize("Search") : Localize("Search maps for Rank 1 replays ...");
	ToolbarOptions.m_pRefreshButton = &RefreshButton;
	ToolbarOptions.m_pFolderButton = &DirectoryButton;
	const ui_widget::SListToolbarResult Toolbar = ui_widget::ListToolbar(ui_widget::ControlContext(Ui()), &SearchInput, View, ToolbarOptions);
	// 搜索/刷新只把行号置为无效；demo 身份保留，若同一场次仍在结果里就继续选中。
	if(Toolbar.m_SearchChanged)
		s_Selection.m_Index = -1;
	if(Toolbar.m_RefreshPressed || Input()->KeyPress(KEY_F5))
	{
		s_Selection.m_Index = -1;
		RankGhost.RefreshManifest();
	}
	GameClient()->m_Tooltips.DoToolTip(&RefreshButton, &Toolbar.m_Layout.m_RefreshRect, Localize("Refresh"));
	if(Toolbar.m_FolderPressed)
	{
		char aPath[IO_MAX_PATH_LENGTH];
		CRankGhost::EnsureFolders(Storage());
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, CRankGhost::DEMO_CACHE_DIR, aPath, sizeof(aPath));
		Client()->ViewFile(aPath);
	}
	GameClient()->m_Tooltips.DoToolTip(&DirectoryButton, &Toolbar.m_Layout.m_FolderRect, Localize("Replays directory"));

	View.HSplitTop(17.0f, &Headers, &View);
	View.HSplitBottom(ui_token::font::BODY + 2.0f * ui_token::spacing::SM, &View, &Status);

	// 与影子列表一致的列定义与表头样式
	static CListBox s_aListBoxes[2];
	CListBox &s_ListBox = s_aListBoxes[ReplayPageIndex];
	s_ListBox.SetCapsuleRows(ui_token::font::BODY);
	// 列表容器圆角按容器长宽推导（与影子列表同一档），表头与状态栏共用。
	const float ContainerRadius = ui_token::list::ContainerRadius(View.w, MainView.h);
	Headers.Draw(ColorRGBA(1, 1, 1, 0.25f), IGraphics::CORNER_T, ContainerRadius);
	// 表头与行同一套列预算（同影子列表）：右侧让出滚动条那一列，左侧让一档内退；
	// 17px 行 + 全量 9 内退 + 16 让位会把窄窗口下的列挤窄，这一档收敛到 6。
	const float RowInsetX = std::min(ui_token::list::RowInsetX(ui_token::font::BODY), 6.0f);
	Headers.VSplitRight(s_ListBox.RowReserveWidth(), &Headers, nullptr);
	Headers.VMargin(RowInsetX, &Headers);

	enum
	{
		COL_ACTIVE = 0,
		COL_MODE,
		COL_NAME,
		COL_TIME,
		COL_DATE,
		COL_STATE,
		NUM_COLS,
	};

	class CColumn
	{
	public:
		const char *m_pCaption;
		int m_Id;
		CUIRect m_Rect;
	};

	// 列宽：固定列按内容宽度申请，玩家与状态列按 6:4 吃掉剩余宽度；
	// 极端窄窗口由布局原语等比压缩固定列，绝不产生负宽度。
	// 测量与行内绘制统一用 BODY，避免用 SMALL 量、用 BODY 画导致文字越界。
	const float ColumnGap = ui_token::spacing::SM;
	const float CellPadX = 2.0f * ui_token::spacing::SM;
	qmclient::rank_demo::SRankListColumnMetrics ColumnMetrics;
	ColumnMetrics.m_AvailableWidth = Headers.w;
	ColumnMetrics.m_Gap = ColumnGap;
	ColumnMetrics.m_ActiveWidth = ui_token::spacing::XL;
	ColumnMetrics.m_ModeWidth = std::max(TextRender()->TextWidth(ui_token::font::BODY, Localize("Mode")), TextRender()->TextWidth(ui_token::font::BODY, Localize("Team"))) + CellPadX;
	ColumnMetrics.m_TimeWidth = std::max(TextRender()->TextWidth(ui_token::font::BODY, Localize("Time")), TextRender()->TextWidth(ui_token::font::BODY, "1h02m03s")) + CellPadX;
	ColumnMetrics.m_DateWidth = std::max(TextRender()->TextWidth(ui_token::font::BODY, Localize("Date")), TextRender()->TextWidth(ui_token::font::BODY, "2000-01-01 00:00")) + CellPadX;
	const qmclient::rank_demo::SRankListColumns Columns = qmclient::rank_demo::LayoutRankListColumns(ColumnMetrics);

	static CColumn s_aCols[] = {
		{"", COL_ACTIVE, {0}},
		{Localizable("Mode"), COL_MODE, {0}},
		{Localizable("Players"), COL_NAME, {0}},
		{Localizable("Time"), COL_TIME, {0}},
		{Localizable("Date"), COL_DATE, {0}},
		{Localizable("Status"), COL_STATE, {0}},
	};
	static_assert(std::size(s_aCols) == qmclient::rank_demo::RANK_LIST_COLUMN_COUNT);

	for(int i = 0; i < NUM_COLS; i++)
	{
		const float Width = std::min(Columns.m_aWidths[i], std::max(0.0f, Headers.w));
		Headers.VSplitLeft(Width, &s_aCols[i].m_Rect, &Headers);
		if(i + 1 < NUM_COLS)
			Headers.VSplitLeft(std::min(ColumnGap, std::max(0.0f, Headers.w)), nullptr, &Headers);
	}

	// 表头点击排序：同一列翻转方向，换列从升序开始；状态列依赖缓存与激活状态，不排序。
	static qmclient::rank_demo::SSortState s_aSortStates[2];
	qmclient::rank_demo::SSortState &SortState = s_aSortStates[ReplayPageIndex];
	const qmclient::rank_demo::ESortColumn aSortColumns[NUM_COLS] = {
		qmclient::rank_demo::ESortColumn::NONE,
		qmclient::rank_demo::ESortColumn::MODE,
		qmclient::rank_demo::ESortColumn::PLAYERS,
		qmclient::rank_demo::ESortColumn::TIME,
		qmclient::rank_demo::ESortColumn::DATE,
		qmclient::rank_demo::ESortColumn::NONE,
	};
	for(int i = 0; i < NUM_COLS; i++)
	{
		const qmclient::rank_demo::ESortColumn SortColumn = aSortColumns[i];
		int Checked = 0;
		if(SortColumn != qmclient::rank_demo::ESortColumn::NONE && SortState.m_Column == SortColumn)
			Checked = SortState.m_Descending ? 2 : 1;
		if(s_aCols[i].m_pCaption[0] != '\0' && DoButton_GridHeader(&s_aCols[i].m_Id, Localize(s_aCols[i].m_pCaption), Checked, &s_aCols[i].m_Rect, SortState.m_Descending))
			qmclient::rank_demo::ToggleSort(SortState, SortColumn);
	}

	View.Draw(ColorRGBA(0, 0, 0, 0.15f), 0, 0);

	constexpr int RANK_SEARCH_DISPLAY_LIMIT = 100;
	const char *pMapName = Client()->GetCurrentMap();
	const bool Searching = SearchInput.GetString()[0] != '\0';
	qmclient::rank_demo::SListSnapshot RankSnapshot;
	const qmclient::rank_demo::SListSnapshot *pSnapshot = nullptr;
	if(MapReplays)
		pSnapshot = &RankGhost.ReplayList(pMapName, SearchInput.GetString(), SortState, s_Selection);
	else
	{
		std::vector<qmclient::rank_demo::SEntry> vCollected = Searching ? RankGhost.CollectSearchEntries(SearchInput.GetString(), 1) : RankGhost.CollectRankEntries(pMapName, 1);
		// 排序作用于全部匹配项，搜索截断只限制最终展示条数；选中项按 demo 身份回填。
		RankSnapshot = qmclient::rank_demo::BuildRankListSnapshot(
			std::move(vCollected), SortState, Searching ? RANK_SEARCH_DISPLAY_LIMIT : 0, s_Selection);
		pSnapshot = &RankSnapshot;
	}
	const qmclient::rank_demo::SListSnapshot &Snapshot = *pSnapshot;
	const std::vector<qmclient::rank_demo::SEntry> &vEntries = Snapshot.m_vEntries;
	const int NumEntries = (int)vEntries.size();
	// 行距只留半档；视口按可用高度收敛到整数行（同影子列表），不随条目数收高度。
	const int ListVisibleRows = std::max(1, (int)((std::max(0.0f, View.h) + ui_token::list::ROW_SPACING) / (17.0f + ui_token::list::ROW_SPACING)));
	s_ListBox.DoAutoSpacing(ui_token::list::ROW_SPACING);
	s_ListBox.SetVisibleRowRange(ListVisibleRows, ListVisibleRows);
	s_ListBox.DoStart(17.0f, NumEntries, 1, 3, Snapshot.m_SelectedIndex, &View, false);

	char aBuf[256];
	for(int i = 0; i < NumEntries; i++)
	{
		const qmclient::rank_demo::SEntry *pEntry = &vEntries[i];
		// 行 ID 必须逐帧稳定：vEntries 每帧重建、元素地址会漂移，用指针作 ID
		// 会让悬停高亮闪烁，这里改用序号。
		const CListboxItem Item = s_ListBox.DoNextItem((const void *)(size_t)(i + 1));
		if(!Item.m_Visible)
			continue;

		const bool Active = RankGhost.IsEntryGhostActive(*pEntry);
		const bool TeamEntry = qmclient::rank_demo::IsTeamEntry(*pEntry);

		// 行配色与影子列表统一：激活金色、队伍浅蓝、单人默认白
		if(Active)
			TextRender()->TextColor(color_cast<ColorRGBA>(ColorHSLA(0.12f, 1.0f, 0.7f)));
		else if(TeamEntry)
			TextRender()->TextColor(ColorRGBA(0.7f, 0.8f, 1.0f, 1.0f));

		for(int c = 0; c < NUM_COLS; c++)
		{
			CUIRect Cell;
			// 列位置沿用表头列矩形（x/w 是同一份列预算）；纵向取行内容矩形。
			Cell.x = s_aCols[c].m_Rect.x;
			Cell.y = Item.m_ContentRect.y;
			Cell.w = s_aCols[c].m_Rect.w;
			Cell.h = Item.m_ContentRect.h;

			const int Id = s_aCols[c].m_Id;
			// 窄窗口下列宽可能被压到 0：零宽格跳过，避免文字引擎把 0 当作不限宽。
			if(Id != COL_ACTIVE && Cell.w <= 0.0f)
				continue;
			if(Id == COL_ACTIVE)
			{
				if(Active)
				{
					Graphics()->WrapClamp();
					Graphics()->TextureSet(GameClient()->m_EmoticonsSkin.m_aSpriteEmoticons[(SPRITE_OOP + 7) - SPRITE_OOP]);
					Graphics()->QuadsBegin();
					IGraphics::CQuadItem QuadItem(Cell.x + Cell.w / 2, Cell.y + Cell.h / 2, 20.0f, 20.0f);
					Graphics()->QuadsDraw(&QuadItem, 1);
					Graphics()->QuadsEnd();
					Graphics()->WrapNormal();
				}
			}
			else if(Id == COL_MODE)
			{
				Ui()->DoLabel(&Cell, TeamEntry ? Localize("Team") : Localize("Solo"), ui_token::font::BODY, TEXTALIGN_ML);
			}
			else if(Id == COL_NAME)
			{
				SLabelProperties Props;
				Props.m_MaxWidth = Cell.w;
				Props.m_EllipsisAtEnd = true;
				if(MapReplays)
				{
					const char *pHistory = pEntry->m_Kept ? Localize("History") : "";
					str_format(aBuf, sizeof(aBuf), "%s%s#%d  %s%s%s%s", pHistory, pEntry->m_Kept ? " " : "", pEntry->m_Rank,
						Searching ? "[" : "", Searching ? pEntry->m_Map.c_str() : "", Searching ? "] " : "", pEntry->m_Names.c_str());
					Ui()->DoLabel(&Cell, aBuf, ui_token::font::BODY, TEXTALIGN_ML, Props);
				}
				else if(Searching)
				{
					// 搜索模式：结果来自不同地图，前置地图名便于区分
					str_format(aBuf, sizeof(aBuf), "[%s] %s", pEntry->m_Map.c_str(), pEntry->m_Names.c_str());
					Ui()->DoLabel(&Cell, aBuf, ui_token::font::BODY, TEXTALIGN_ML, Props);
				}
				else
					Ui()->DoLabel(&Cell, pEntry->m_Names.c_str(), ui_token::font::BODY, TEXTALIGN_ML, Props);
			}
			else if(Id == COL_TIME)
			{
				FormatRankTimeHms(str_tofloat(pEntry->m_Time.c_str()), aBuf, sizeof(aBuf));
				Ui()->DoLabel(&Cell, aBuf, ui_token::font::BODY, TEXTALIGN_ML);
			}
			else if(Id == COL_DATE)
			{
				if(pEntry->m_Ts > 0)
					str_timestamp_ex((time_t)pEntry->m_Ts, aBuf, sizeof(aBuf), FORMAT_SPACE);
				else
					str_copy(aBuf, "-");
				Ui()->DoLabel(&Cell, aBuf, ui_token::font::BODY, TEXTALIGN_ML);
			}
			else if(Id == COL_STATE)
			{
				// 该条目正在下载/转换时，状态列改为「文案 + 进度条」，完成后再回到缓存状态。
				CRankGhost::EEntryTaskPhase TaskPhase = CRankGhost::EEntryTaskPhase::NONE;
				int TaskPercent = 0;
				if(RankGhost.EntryTaskProgress(*pEntry, TaskPhase, TaskPercent))
				{
					TextRender()->TextColor(TextRender()->DefaultTextColor());
					const auto &Theme = Ui()->QmControlTheme();
					const auto TaskLayout = qmclient::rank_demo::LayoutRankTaskProgress(Cell.w, Cell.h, ui_token::spacing::SM);
					CUIRect TaskText = Cell;
					TaskText.w = TaskLayout.m_TextWidth;
					CUIRect TaskBar = {Cell.x + TaskLayout.m_BarX, Cell.y + TaskLayout.m_BarY, TaskLayout.m_BarWidth, TaskLayout.m_BarHeight};
					SLabelProperties TaskProps;
					TaskProps.m_MaxWidth = TaskText.w;
					TaskProps.m_EllipsisAtEnd = true;
					if(TaskPhase == CRankGhost::EEntryTaskPhase::DOWNLOAD)
						str_format(aBuf, sizeof(aBuf), Localize("Downloading %d%%"), std::clamp(TaskPercent, 0, 100));
					else
						str_format(aBuf, sizeof(aBuf), Localize("Converting %d%%"), std::clamp(TaskPercent, 0, 100));
					if(TaskText.w > 0.0f)
						Ui()->DoLabel(&TaskText, aBuf, ui_token::font::SMALL, TEXTALIGN_ML, TaskProps);
					if(TaskBar.w > 0.0f)
					{
						const float BarRadius = TaskBar.h * 0.5f;
						DrawRoundedSurface(Ui(), TaskBar, Theme.m_Selected, ColorRGBA(), BarRadius);
						if(TaskPercent > 0)
						{
							CUIRect Fill = TaskBar;
							Fill.w = std::min(TaskBar.w, std::max(TaskBar.h, TaskBar.w * std::clamp(TaskPercent, 0, 100) / 100.0f));
							DrawRoundedSurface(Ui(), Fill, Theme.m_Accent, ColorRGBA(), BarRadius);
						}
					}
				}
				else
				{
					const char *pState = Localize("Not downloaded");
					if(Active)
					{
						const int Count = RankGhost.LoadedGhostCountForEntry(*pEntry);
						if(Count > 1)
						{
							str_format(aBuf, sizeof(aBuf), Localize("Ghost active (%d)"), Count);
							pState = aBuf;
						}
						else
							pState = Localize("Ghost active");
					}
					else if(RankGhost.IsEntryGhostCached(*pEntry, aBuf, sizeof(aBuf)))
						pState = Localize("Ghost ready");
					else if(RankGhost.IsEntryDemoCached(*pEntry, aBuf, sizeof(aBuf)))
						pState = Localize("Replay downloaded");
					else if(RankGhost.IsDemoDownloadQueued(pEntry->m_Demo.c_str()))
						pState = Localize("Task running ...");
					SLabelProperties StateProps;
					StateProps.m_MaxWidth = Cell.w;
					StateProps.m_EllipsisAtEnd = true;
					Ui()->DoLabel(&Cell, pState, ui_token::font::BODY, TEXTALIGN_ML, StateProps);
				}
			}
		}

		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}

	// 必须关闭列表的滚动/裁剪区域：否则裁剪会泄漏到本帧后续绘制与下一帧，
	// 导致底部按钮与顶部菜单 tab 栏被裁掉、高亮随热项状态闪烁。
	const int SelectedIndex = s_ListBox.DoEnd();
	qmclient::rank_demo::CommitListSelection(s_Selection, vEntries, SelectedIndex);

	const bool Busy = RankGhost.IsBusy() || RankGhost.HasDemoDownload();
	const CRankGhost::EManifestState ManifestState = RankGhost.ManifestState();

	// 列表状态统一在内容区居中显示，关闭裁剪后绘制，避免提示被裁掉。
	if(NumEntries == 0 || ManifestState == CRankGhost::EManifestState::LOADING || ManifestState == CRankGhost::EManifestState::FAILED)
	{
		const char *pStatusText = Localize("Replay list: not loaded yet");
		if(ManifestState == CRankGhost::EManifestState::LOADING)
			pStatusText = Localize("Replay list: loading ...");
		else if(ManifestState == CRankGhost::EManifestState::FAILED)
			pStatusText = Localize("Replay list: failed to load, press Refresh to retry");
		else if(ManifestState == CRankGhost::EManifestState::READY)
			pStatusText = Busy ? Localize("Task running ...") : (MapReplays ? Localize("No results") : (Searching ? Localize("No matching Rank 1 replay") : Localize("No Rank 1 replay for the current map (not generated by the official service yet)")));
		char aTaskBuf[128];
		if(RankGhost.DescribeTask(aTaskBuf, sizeof(aTaskBuf)))
			pStatusText = aTaskBuf;
		CUIRect Message = View;
		Message.VMargin(10.0f, &Message);
		SLabelProperties LabelProps;
		LabelProps.m_EllipsisAtEnd = true;
		TextRender()->TextColor(1.0f, 1.0f, 1.0f, 0.6f);
		Ui()->DoLabel(&Message, pStatusText, 14.0f, TEXTALIGN_MC, LabelProps);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}

	// 底部操作栏：当前条目动作，按钮统一胶囊样式并按文案宽度排布。
	Status.Draw(ColorRGBA(0, 0, 0, 0.15f), IGraphics::CORNER_B, ContainerRadius);
	Status.HMargin(ui_token::spacing::XS, &Status);
	Status.VMargin(RowInsetX, &Status);

	if(SelectedIndex >= 0 && SelectedIndex < NumEntries)
	{
		const qmclient::rank_demo::SEntry &Entry = vEntries[SelectedIndex];

		char aDemoPath[IO_MAX_PATH_LENGTH];
		const bool DemoCached = RankGhost.IsEntryDemoCached(Entry, aDemoPath, sizeof(aDemoPath));
		const bool GhostActive = RankGhost.IsEntryGhostActive(Entry);
		CRankGhost::EEntryTaskPhase EntryTaskPhase = CRankGhost::EEntryTaskPhase::NONE;
		int EntryTaskPercent = 0;
		const bool EntryTaskActive = RankGhost.EntryTaskProgress(Entry, EntryTaskPhase, EntryTaskPercent);
		const bool DownloadQueued = RankGhost.IsDemoDownloadQueued(Entry.m_Demo.c_str());
		// 回放下载与影子转换/加载已解耦：别的条目正在下载时，本条目仍可加载、观看或播放。
		// 只有主转换任务或本条目自己的下载/转换进行中才禁用相关动作。
		const bool TaskBusy = RankGhost.IsBusy();
		const bool EntryDownloadBusy = EntryTaskActive || DownloadQueued;
		const bool EntryActionBusy = TaskBusy || EntryDownloadBusy;
		const bool ItemActivated = s_ListBox.WasItemActivated();
		// 双击语义与按钮共用一份判定：未缓存→下载，已缓存→加载影子，任务中→忽略。
		const qmclient::rank_demo::ERowActivation Activation =
			ItemActivated ? qmclient::rank_demo::ResolveRowActivation(EntryActionBusy, GhostActive, DemoCached) : qmclient::rank_demo::ERowActivation::NONE;

		// 右侧动作（全部常驻，不可用/进行中置灰）：影子加载 | 画面内回放 | 下载回放 | 播放回放 | 删除。
		// 主操作固定在最右、删除固定在最后，与影子页的动作栏顺序一致。
		static CButtonContainer s_GhostButton;
		const char *pGhostText = GhostActive ? Localize("Deactivate ghost") : Localize("Load as ghost");
		{
			const CUIRect Button = NextIngameActionButton(Status, pGhostText);
			if(Button.w > 0.0f && (DoIngameMenuButton(Page, GhostActive ? "ingame-rank-demo-ghost-off" : "ingame-rank-demo-ghost-on", &s_GhostButton,
						       pGhostText, 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::PILL, EntryActionBusy) ||
						      Activation == qmclient::rank_demo::ERowActivation::LOAD_GHOST))
			{
				if(GhostActive)
					RankGhost.RequestGhostOff();
				else
					RankGhost.RequestGhostForDemo(Entry.m_Demo.c_str());
			}
		}

		static CButtonContainer s_ViewButton;
		const bool ViewActiveHere = GhostActive && GameClient()->ReplaySessionStatus().ViewMode();
		{
			const char *pViewText = ViewActiveHere ? Localize("Exit replay view") : Localize("View replay");
			const CUIRect Button = NextIngameActionButton(Status, pViewText);
			if(Button.w > 0.0f && DoIngameMenuButton(Page, ViewActiveHere ? "ingame-rank-demo-view-off" : "ingame-rank-demo-view-on", &s_ViewButton,
						      pViewText, 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::PILL, EntryActionBusy && !ViewActiveHere))
			{
				if(ViewActiveHere)
					RankGhost.ViewStop();
				else
					RankGhost.RequestGhostViewForDemo(Entry.m_Demo.c_str());
			}
		}

		static CButtonContainer s_DownloadButton;
		{
			const CUIRect Button = NextIngameActionButton(Status, Localize("Download replay"));
			// 双击行等同「下载回放」：未缓存且没有其它任务时直接开始下载。
			if(Button.w > 0.0f && (DoIngameMenuButton(Page, "ingame-rank-demo-download", &s_DownloadButton, Localize("Download replay"), 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::PILL, DemoCached || DownloadQueued || EntryTaskActive) ||
						      Activation == qmclient::rank_demo::ERowActivation::DOWNLOAD_REPLAY))
				RankGhost.RequestDemoDownload(Entry.m_Demo.c_str());
		}

		static CButtonContainer s_PlayButton;
		{
			const CUIRect Button = NextIngameActionButton(Status, Localize("Play replay"));
			if(Button.w > 0.0f && DoIngameMenuButton(Page, "ingame-rank-demo-play", &s_PlayButton, Localize("Play replay"), 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::PILL, TaskBusy || EntryDownloadBusy || !DemoCached))
			{
				str_copy(m_aPendingRankDemoPlayPath, aDemoPath, sizeof(m_aPendingRankDemoPlayPath));
				// 播放回放必然断开服务器：Cancel/OK + 危险色。
				s_RankDemoPlayConfirm.Reset();
				s_RankDemoPlayConfirm.DefaultButtons();
				s_RankDemoPlayConfirm.m_Tone = CUi::SConfirmPopupContext::ETone::DANGER;
				str_copy(s_RankDemoPlayConfirm.m_aMessage, Localize("Are you sure that you want to disconnect and play this demo?"), sizeof(s_RankDemoPlayConfirm.m_aMessage));
				Ui()->ShowPopupConfirm(Ui()->MouseX(), Ui()->MouseY(), &s_RankDemoPlayConfirm);
				s_RankDemoPlayPending = true;
			}
		}

		static CButtonContainer s_DeleteButton;
		{
			const CUIRect Button = NextIngameActionButton(Status, Localize("Delete"));
			if(Button.w > 0.0f && DoIngameMenuButton(Page, "ingame-rank-demo-delete", &s_DeleteButton, Localize("Delete"), 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::PILL, TaskBusy || EntryDownloadBusy))
				RankGhost.DeleteEntryCache(Entry);
		}

		// 官方 watch 链接是只读动作，不受下载/转换任务禁用；按钮靠左，避免挤占主操作。
		{
			CUIRect LinkButton = Status;
			if(LinkButton.w >= LinkButton.h)
				LinkButton.VSplitLeft(LinkButton.h, &LinkButton, &Status);
			else
				LinkButton.w = 0.0f;
			if(LinkButton.w > 0.0f)
			{
				if(Status.w > ui_token::spacing::XS)
					Status.VSplitLeft(ui_token::spacing::XS, nullptr, &Status);
				static CButtonContainer s_OpenWebsiteButton;
				if(Ui()->DoButton_QmIcon(&s_OpenWebsiteButton, EQmIcon::ARROW_UP_RIGHT_FROM_SQUARE, FONT_ICON_ARROW_UP_RIGHT_FROM_SQUARE, 0, &LinkButton, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL))
				{
					char aEncoded[384];
					char aUrl[640];
					if(!Entry.m_Uuid.empty())
					{
						EscapeUrl(aEncoded, sizeof(aEncoded), Entry.m_Uuid.c_str());
						if(!Entry.m_Time.empty())
						{
							char aEncodedTime[64];
							EscapeUrl(aEncodedTime, sizeof(aEncodedTime), Entry.m_Time.c_str());
							str_format(aUrl, sizeof(aUrl), "https://ddnet.org/watch/?uuid=%s&time=%s", aEncoded, aEncodedTime);
						}
						else
							str_format(aUrl, sizeof(aUrl), "https://ddnet.org/watch/?uuid=%s", aEncoded);
					}
					else
					{
						EscapeUrl(aEncoded, sizeof(aEncoded), Entry.m_Demo.c_str());
						str_format(aUrl, sizeof(aUrl), "https://ddnet.org/watch/?demo=demos/%s", aEncoded);
					}
					Client()->ViewLink(aUrl);
				}
				GameClient()->m_Tooltips.DoToolTip(&s_OpenWebsiteButton, &LinkButton, Localize("Website"));
			}
		}
	}
}

void CMenus::RenderMapReplays(CUIRect MainView)
{
	RenderReplayPage(MainView, true);
}

void CMenus::RenderRankDemo(CUIRect MainView)
{
	RenderReplayPage(MainView, false);
}

void CMenus::PopupConfirmRankDemoPlay()
{
	const char *pError = Client()->DemoPlayer_Play(m_aPendingRankDemoPlayPath, IStorage::TYPE_SAVE);
	m_aPendingRankDemoPlayPath[0] = '\0';
	if(pError)
	{
		// 错误文本可能较长且需要读清楚：居中单按钮 Alert，不降级为 Toast。
		static CUi::SMessagePopupContext s_RankDemoError;
		str_copy(s_RankDemoError.m_aMessage, pError, sizeof(s_RankDemoError.m_aMessage));
		s_RankDemoError.ErrorColor();
		Ui()->ShowPopupMessage(0.0f, 0.0f, &s_RankDemoError);
	}
}
