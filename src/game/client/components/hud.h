/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_HUD_H
#define GAME_CLIENT_COMPONENTS_HUD_H
#include <engine/client.h>
#include <engine/gfx/material_filter.h>
#include <engine/graphics.h>
#include <engine/shared/protocol.h>
#include <engine/textrender.h>

#include <generated/protocol.h>

#include <game/client/QmUi/QmBadgeGeometry.h>
#include <game/client/QmUi/QmFinishSummary.h>
#include <game/client/QmUi/QmFinishSummaryMotion.h>
#include <game/client/QmUi/QmFinishSummarySurface.h>
#include <game/client/QmUi/QmIslandIdleEasterEgg.h>
#include <game/client/QmUi/QmIslandMessage.h>
#include <game/client/QmUi/QmIslandSwapSlice.h>
#include <game/client/QmUi/QmIslandVotePanel.h>
#include <game/client/QmUi/QmLayout.h>
#include <game/client/QmUi/QmLegacyMediaHud.h>
#include <game/client/QmUi/QmLyricsHud.h>
#include <game/client/component.h>
#include <game/client/components/hud_frozen_tee_state.h>
#include <game/client/components/hud_media_island_logic.h>
#include <game/client/components/qmclient/gores_drown_tracker.h>
#include <game/client/components/qmclient/gores_relative_progress.h>
#include <game/client/components/qmclient/hook_countdown.h>
#include <game/client/components/qmclient/hud_island_soft_body.h>
#include <game/client/components/qmclient/hud_map_progress.h>
#include <game/client/components/qmclient/hud_readout.h>
#include <game/client/components/qmclient/hud_weapon_bar_anim.h>
#include <game/client/components/qmclient/media_cover_spin.h>
#include <game/client/components/qmclient/scoreboard_score_format.h>
#include <game/client/components/system_media_controls.h>
#include <game/client/ui_rect.h>
#include <game/teamscore.h>
#include <game/voting.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

// 自由视角用 SPEC_FREEVIEW，没有有效目标时不显示小调试信息。
constexpr std::optional<int> QmHudMiniDebugTarget(bool Spectating, int LocalClientId, int SpectatorId)
{
	if(Spectating && SpectatorId == SPEC_FREEVIEW)
		return SPEC_FREEVIEW;

	const int ClientId = Spectating ? SpectatorId : LocalClientId;
	if(!QmHudHasClientTarget(ClientId))
		return std::nullopt;
	return ClientId;
}

constexpr int QmHudMapProgressTeeTarget(int ProgressClientId, int LocalClientId, int SnapLocalClientId)
{
	if(QmHudHasClientTarget(ProgressClientId))
		return ProgressClientId;
	if(QmHudHasClientTarget(LocalClientId))
		return LocalClientId;
	return QmHudHasClientTarget(SnapLocalClientId) ? SnapLocalClientId : -1;
}

constexpr float QmHudNinjaProgress(int64_t EndTick, int CurrentTick, int DurationTicks)
{
	if(DurationTicks <= 0)
		return 0.0f;
	const int64_t FullTick = static_cast<int64_t>(CurrentTick) + DurationTicks;
	const int64_t RemainingTicks = std::clamp<int64_t>(EndTick, CurrentTick, FullTick) - CurrentTick;
	return static_cast<float>(RemainingTicks) / DurationTicks;
}

constexpr float QmHudRaceEffectAlpha(int CurrentTick, int ReceivedTick, int TickSpeed)
{
	if(TickSpeed <= 0)
		return 0.0f;
	const int64_t ElapsedTicks = static_cast<int64_t>(CurrentTick) - ReceivedTick;
	const int64_t RemainingTicks = std::clamp(6LL * TickSpeed - ElapsedTicks, 0LL, 2LL * TickSpeed);
	return static_cast<float>(RemainingTicks) / (2LL * TickSpeed);
}

// 排名沿用快照的分数顺序。只记录编号和名次，不跨快照保存指针或人物外观。
class CHudScoreRows
{
	uint64_t m_Revision = 0;
	int m_LocalId = -1;
	bool m_LocalPlaying = false;
	bool m_Valid = false;
	int m_SecondRank = 2;

public:
	int m_aIds[2] = {-1, -1};
	int m_LocalRow = -1;
	char m_aaRank[2][16] = {"1.", "2."};

	void Prepare(uint64_t Revision, const CNetObj_PlayerInfo *const (&apByScore)[MAX_CLIENTS], int LocalId, bool LocalPlaying)
	{
		if(m_Valid && Revision == m_Revision && LocalId == m_LocalId && LocalPlaying == m_LocalPlaying)
			return;
		m_Valid = true;
		m_Revision = Revision;
		m_LocalId = LocalId;
		m_LocalPlaying = LocalPlaying;
		m_LocalRow = -1;
		m_aIds[0] = m_aIds[1] = -1;
		int Next = 0;
		for(int Row = 0; Row < 2 && Next < MAX_CLIENTS && apByScore[Next]; ++Next)
		{
			const auto &Info = *apByScore[Next];
			if(Info.m_Team == TEAM_SPECTATORS)
				continue;
			if(Info.m_ClientId == LocalId)
				m_LocalRow = Row;
			m_aIds[Row++] = Info.m_ClientId;
		}
		int Rank = 2;
		if(m_LocalRow == -1 && LocalPlaying)
		{
			for(; Next < MAX_CLIENTS && apByScore[Next]; ++Next)
			{
				const auto &Info = *apByScore[Next];
				if(Info.m_Team != TEAM_SPECTATORS)
					++Rank;
				if(Info.m_ClientId == LocalId)
				{
					m_aIds[1] = LocalId;
					m_LocalRow = 1;
					break;
				}
			}
		}
		if(Rank != m_SecondRank)
		{
			m_SecondRank = Rank;
			str_format(m_aaRank[1], sizeof(m_aaRank[1]), "%d.", Rank);
		}
	}
};

struct SScoreInfo
{
	SScoreInfo()
	{
		Reset();
	}

	void Reset()
	{
		m_TextRankContainerIndex.Reset();
		m_TextScoreContainerIndex.Reset();
		m_OptionalNameTextContainerIndex.Reset();
		m_aScoreText[0] = 0;
		m_aRankText[0] = 0;
		m_aPlayerNameText[0] = 0;
		m_ScoreTextWidth = 0.f;
		m_RankTextWidth = 0.f;
		m_Initialized = false;
	}

	static bool NeedsTextContainer(const STextContainerIndex &Index, const char *pText)
	{
		return pText[0] != '\0' && !Index.Valid();
	}

	STextContainerIndex m_TextRankContainerIndex;
	STextContainerIndex m_TextScoreContainerIndex;
	float m_ScoreTextWidth;
	float m_RankTextWidth;
	char m_aScoreText[16];
	char m_aRankText[16];
	char m_aPlayerNameText[MAX_NAME_LENGTH];
	STextContainerIndex m_OptionalNameTextContainerIndex;

	bool m_Initialized;
};

struct SHudGameTimerInfo
{
	bool m_Visible = false;
	bool m_IsCritical = false;
	float m_Alpha = 1.0f;
	float m_FontSize = 10.0f;
	float m_X = 0.0f;
	float m_Y = 2.0f;
	float m_W = 0.0f;
	char m_aText[32] = {};
};

class CHud : public CComponent
{
	static constexpr int SWITCH_COUNTDOWN_MAX_LINES = 3;
	float m_Width, m_Height;
	CUIRect m_FrozenHudRect{};
	mutable CHudTeamRoster m_HudTeamRoster;
	mutable CHudFrozenSummary m_FrozenSummary;

	int m_HudQuadContainerIndex;
	SScoreInfo m_aScoreInfo[2];
	CHudScoreRows m_ScoreRows;
	scoreboard_score::CScoreText<16> m_aScoreLabels[2];
	scoreboard_score::CPlayerLabel<false> m_aScoreNames[2];
	STextContainerIndex m_DDRaceEffectsTextContainerIndex;
	qm_hud::CSpeedFeedback m_SpeedFeedback;
	struct SMovementLabels
	{
		std::array<qm_hud::SMovementValue, 2> m_aPosition;
		std::array<qm_hud::SMovementValue, 2> m_aSpeed;
		qm_hud::SMovementValue m_Angle;
		std::optional<STextContainerLayout> m_Layout;
		vec2 m_Origin{};
	};
	SMovementLabels m_MovementLabels;
	// 可见性、避让和实际绘制共用当帧读数，动画进度与透明度仍按显示时钟推进。
	struct SFrameLabels
	{
		std::optional<SHudGameTimerInfo> m_Timer;
		std::optional<std::array<char, 512>> m_Recording;
		std::optional<std::array<char, 32>> m_Team;
		std::optional<std::array<char, 16>> m_LocalTime;

		void BeginFrame()
		{
			m_Timer.reset();
			m_Recording.reset();
			m_Team.reset();
			m_LocalTime.reset();
		}
	};
	mutable SFrameLabels m_FrameLabels;
	struct STimerMetrics
	{
		STextContainerLayout m_Layout{};
		uint64_t m_AtlasRevision = 0;
		std::array<float, 5> m_aWidths{};
	};
	mutable std::optional<STimerMetrics> m_TimerMetrics;
	mutable std::optional<int64_t> m_TimerCentiseconds;
	mutable char m_aTimerText[32]{};
	const SHudGameTimerInfo &GameTimerInfo() const;
	const char *RecordingText() const;
	const char *IslandTeamText() const;
	const char *LocalTimeText() const;
	uint64_t m_DiagnosticLossSignature = UINT64_MAX;
	struct SHudLocalTimeV2AnimState
	{
		float m_TargetBoxX = 0.0f;
		float m_TargetBoxW = 0.0f;
		float m_TargetTextX = 0.0f;
		bool m_Initialized = false;

		void Reset()
		{
			m_TargetBoxX = 0.0f;
			m_TargetBoxW = 0.0f;
			m_TargetTextX = 0.0f;
			m_Initialized = false;
		}
	};
	SHudLocalTimeV2AnimState m_LocalTimeV2AnimState;
	struct SHudMediaIslandAnimState
	{
		static constexpr int SATELLITE_MAX_ITEMS = IGraphics::MEDIA_ISLAND_SDF_MAX_ITEMS;
		static constexpr int SATELLITE_LIVE_MAX_ITEMS = SATELLITE_MAX_ITEMS;

		enum class EVisualState
		{
			MINIMIZED,
			EXPANDED,
		};

		EVisualState m_VisualState = EVisualState::MINIMIZED;
		int64_t m_ExpandUntilTick = 0;
		int64_t m_TrackDetailsUntilTick = 0;
		bool m_LyricsActive = false;
		float m_TargetX = 0.0f;
		float m_TargetWidth = 0.0f;
		float m_TargetHeight = 0.0f;
		struct SSwapSlice
		{
			bool m_Active = false;
			int64_t m_CloseStart = 0;
			float m_Elapsed = 0.0f;
			qm_island_swap::SSwapWallClock m_WallClock;
			char m_aFromName[MAX_NAME_LENGTH]{}, m_aToName[MAX_NAME_LENGTH]{};
			int m_FromClientId = -1, m_ToClientId = -1;
		} m_SwapSlice;
		bool m_SwapNeedsPanelWidth = false;
		bool m_VoteWasActive = false;
		bool m_VoteActive = false;
		int64_t m_VoteLastTick = 0;
		float m_VoteCloseElapsed = 0.0f;
		char m_aVoteDescription[VOTE_DESC_LENGTH]{}, m_aVoteReason[VOTE_REASON_LENGTH]{};
		char m_aVoteYesKey[64]{}, m_aVoteNoKey[64]{};
		std::optional<uint64_t> m_VoteBindRevision;
		qm_island_vote::SVoteRenderInput m_Vote;
		uint64_t m_FinishSummaryId = 0;
		float m_FinishSummaryProgress = 0.0f;
		float m_FinishSummaryCloseStart = 0.0f;
		qm_finish_summary::CContentCache m_FinishSummaryContent;
		qm_finish_summary::CCardMotion m_FinishSummaryMotion;
		qm_finish_summary::CIslandMorph m_FinishSummaryMorph;
		float m_TargetTitleAlpha = 0.0f;
		float m_TargetTitleOffset = 0.0f;
		float m_TargetSpectatorAlpha = 0.0f;
		float m_TargetBottomAlpha = 0.0f;
		float m_TargetCoverInAlpha = 1.0f;
		float m_TargetCoverOutAlpha = 0.0f;
		float m_TargetCoverInScale = 1.0f;
		float m_TargetCoverOutScale = 1.0f;
		float m_TargetTrackTitleInAlpha = 1.0f;
		float m_TargetTrackTitleOutAlpha = 0.0f;
		float m_TargetTrackTitleInOffset = 0.0f;
		float m_TargetTrackTitleOutOffset = 0.0f;
		float m_TargetTrackMetaInAlpha = 1.0f;
		float m_TargetTrackMetaOutAlpha = 0.0f;
		float m_TargetTrackMetaInOffset = 0.0f;
		float m_TargetTrackMetaOutOffset = 0.0f;
		SHudMediaIslandWaveformClock m_WaveformClock;
		// 圆形封面的自转（播放才转、暂停定格），与计分板媒体条共用同一份状态实现。
		SQmMediaCoverSpin m_CoverSpin;
		CQmIslandIdleEasterEgg m_IdleEgg;
		std::array<int, 14> m_aLastActivity{};
		vec2 m_LastMouse{};
		CHudIslandSoftBody m_SoftBody;
		int64_t m_SoftBodyLastTick = 0;
		bool m_WaveformWasPlaying = false;
		bool m_WaveformSettling = false;
		int64_t m_WaveformSettleStartTick = 0;
		float m_WaveformSettleSampleTime = 0.0f;
		bool m_LayoutInitialized = false;
		bool m_HasTrackIdentity = false;
		SHudMediaIslandTrackSnapshot m_CurrentTrack;
		SHudMediaIslandTrackSnapshot m_OutgoingTrack;
		bool m_TrackTransitionActive = false;
		bool m_TrackTransitionNeedsNodeReset = false;
		int64_t m_TrackTransitionStartTick = 0;
		float m_OldTrackExitProgress = 1.0f;
		float m_NewTrackEnterProgress = 1.0f;
		bool m_CapsuleMorphActive = false;
		bool m_CapsuleMorphNeedsCapture = false;
		float m_CapsuleMorphFromX = 0.0f;
		float m_CapsuleMorphFromWidth = 0.0f;
		float m_CapsuleMorphFromHeight = 0.0f;
		struct SSatelliteItem
		{
			bool m_Used = false;
			bool m_Active = false;
			bool m_Seen = false;
			bool m_NodeInitialized = false;
			bool m_Completed = false;
			bool m_SwapOutgoing = false;
			EHudMediaIslandCountdownType m_Type = EHudMediaIslandCountdownType::SWAP;
			int m_Id = 0;
			int64_t m_TriggerTick = 0;
			int64_t m_ExitStartTick = 0;
			float m_Progress = 0.0f;
			// 分离弹簧：内部是位移/速度，朝目标（分离 1、收回 0）收敛。
			SHudMediaIslandBlobSpring m_LiquidSpring;
			int64_t m_LiquidLastTick = 0;
			float m_LiquidOriginCenterX = 0.0f;
			float m_LiquidOriginWidth = 0.0f;

			void Reset()
			{
				*this = {};
			}
		};
		std::array<SSatelliteItem, SATELLITE_MAX_ITEMS> m_aSatelliteItems{};
		bool m_SatelliteGroupInitialized = false;
		float m_TargetSatelliteX = 0.0f;
		float m_TargetSatelliteWidth = 0.0f;
		float m_TargetSatelliteAlpha = 0.0f;
		SHudMediaIslandBlobSpring m_SpectatorLiquidSpring;
		int64_t m_SpectatorLiquidLastTick = 0;
		int m_SpectatorDisplayCount = 0;
		float m_SpectatorIconProgress = 1.0f;
		int64_t m_SpectatorIconLastTick = 0;
		bool m_SpectatorHadWatchers = false;
		float m_SpectatorExitLiquidStart = 0.0f;
		float m_SpectatorExitIconStart = 1.0f;

		void StartCapsuleMorph()
		{
			m_CapsuleMorphActive = true;
			m_CapsuleMorphNeedsCapture = true;
		}

		// 左侧倒计时副岛包括仍在收回的项目。
		bool HasVisibleCountdownSatellite() const
		{
			for(const SSatelliteItem &Item : m_aSatelliteItems)
			{
				if(Item.m_Used)
					return true;
			}
			return false;
		}

		bool HasVisibleSatellite() const
		{
			// 观战卫星长在主岛右侧，与左侧倒计时副岛一起算作副岛。
			return m_SpectatorLiquidSpring.m_Progress > 0.0f || HasVisibleCountdownSatellite();
		}

		void Reset()
		{
			m_VisualState = EVisualState::MINIMIZED;
			m_ExpandUntilTick = 0;
			m_TrackDetailsUntilTick = 0;
			m_LyricsActive = false;
			m_TargetX = 0.0f;
			m_TargetWidth = 0.0f;
			m_TargetHeight = 0.0f;
			m_SwapSlice = {};
			m_SwapNeedsPanelWidth = false;
			m_VoteWasActive = false;
			m_VoteActive = false;
			m_VoteLastTick = 0;
			m_VoteCloseElapsed = 0.0f;
			m_VoteBindRevision.reset();
			m_Vote = {};
			m_FinishSummaryId = 0;
			m_FinishSummaryProgress = 0.0f;
			m_FinishSummaryCloseStart = 0.0f;
			m_FinishSummaryContent = {};
			m_FinishSummaryMotion = {};
			m_FinishSummaryMorph.Reset();
			m_TargetTitleAlpha = 0.0f;
			m_TargetTitleOffset = 0.0f;
			m_TargetSpectatorAlpha = 0.0f;
			m_TargetBottomAlpha = 0.0f;
			m_TargetCoverInAlpha = 1.0f;
			m_TargetCoverOutAlpha = 0.0f;
			m_TargetCoverInScale = 1.0f;
			m_TargetCoverOutScale = 1.0f;
			m_TargetTrackTitleInAlpha = 1.0f;
			m_TargetTrackTitleOutAlpha = 0.0f;
			m_TargetTrackTitleInOffset = 0.0f;
			m_TargetTrackTitleOutOffset = 0.0f;
			m_TargetTrackMetaInAlpha = 1.0f;
			m_TargetTrackMetaOutAlpha = 0.0f;
			m_TargetTrackMetaInOffset = 0.0f;
			m_TargetTrackMetaOutOffset = 0.0f;
			m_WaveformClock.Reset();
			m_CoverSpin.Reset();
			m_IdleEgg = {};
			m_aLastActivity = {};
			m_LastMouse = {};
			m_SoftBody.Reset();
			m_SoftBodyLastTick = 0;
			m_WaveformWasPlaying = false;
			m_WaveformSettling = false;
			m_WaveformSettleStartTick = 0;
			m_WaveformSettleSampleTime = 0.0f;
			m_LayoutInitialized = false;
			m_HasTrackIdentity = false;
			m_CurrentTrack.Reset();
			m_OutgoingTrack.Reset();
			m_TrackTransitionActive = false;
			m_TrackTransitionNeedsNodeReset = false;
			m_TrackTransitionStartTick = 0;
			m_OldTrackExitProgress = 1.0f;
			m_NewTrackEnterProgress = 1.0f;
			m_CapsuleMorphActive = false;
			m_CapsuleMorphNeedsCapture = false;
			m_CapsuleMorphFromX = 0.0f;
			m_CapsuleMorphFromWidth = 0.0f;
			m_CapsuleMorphFromHeight = 0.0f;
			for(SSatelliteItem &Item : m_aSatelliteItems)
				Item.Reset();
			m_SatelliteGroupInitialized = false;
			m_TargetSatelliteX = 0.0f;
			m_TargetSatelliteWidth = 0.0f;
			m_TargetSatelliteAlpha = 0.0f;
			m_SpectatorLiquidSpring = {};
			m_SpectatorLiquidLastTick = 0;
			m_SpectatorDisplayCount = 0;
			m_SpectatorIconProgress = 1.0f;
			m_SpectatorIconLastTick = 0;
			m_SpectatorHadWatchers = false;
			m_SpectatorExitLiquidStart = 0.0f;
			m_SpectatorExitIconStart = 1.0f;
		}
	};
	SHudMediaIslandAnimState m_MediaIslandAnimState;
	struct SHudMediaIslandFrameCache
	{
		uint64_t m_Frame = 0;
		bool m_Valid = false;
		bool m_HasMediaState = false;
		CSystemMediaControls::SState m_MediaState{};
		bool m_ShowLyrics = false;
		bool m_LyricsActive = false;
		char m_aLyrics[1024] = {};
		char m_aLyricsTranslation[1024] = {};
		int m_LyricsRowCount = 0;
		ColorRGBA m_LyricsColor = ColorRGBA(0.97f, 0.98f, 1.0f, 0.90f);
		int m_SpectatorCount = 0;
		SHudFrozenTeamInfo m_FrozenTeam;
		bool m_HasVisible = false;
		bool m_AvoidanceValid = false;
		float m_AvoidanceRight = 0.0f;

		void Reset()
		{
			*this = {};
			m_LyricsColor = ColorRGBA(0.97f, 0.98f, 1.0f, 0.90f);
		}
	};
	mutable SHudMediaIslandFrameCache m_MediaIslandFrameCache;
	material::CFilterTarget m_DummyMiniViewRenderTarget;
	struct SHudRecordingStatusAnimState
	{
		float m_TargetWidth = 0.0f;
		float m_TargetAlpha = 0.0f;
		float m_TargetTextAlpha = 0.0f;
		// 状态区「单行 ↔ 两行」的混合系数（0=单行，1=两行），驱动字号、行位置与
		// 次行透明度，让录像/冻结状态的出现与消失是过渡而不是一帧换版。
		float m_TargetStackBlend = 0.0f;
		// 上一帧的次行文本：行数回落时用来淡出，避免整行瞬间消失。
		char m_aSecondaryCache[192] = {};
		bool m_Initialized = false;

		void Reset()
		{
			m_TargetWidth = 0.0f;
			m_TargetAlpha = 0.0f;
			m_TargetTextAlpha = 0.0f;
			m_TargetStackBlend = 0.0f;
			m_aSecondaryCache[0] = '\0';
			m_Initialized = false;
		}
	};
	SHudRecordingStatusAnimState m_RecordingStatusAnimState;
	struct SHudSwitchCountdownAnimState
	{
		float m_aTargetX[SWITCH_COUNTDOWN_MAX_LINES] = {0.0f, 0.0f, 0.0f};
		float m_aTargetY[SWITCH_COUNTDOWN_MAX_LINES] = {0.0f, 0.0f, 0.0f};
		float m_aTargetAlpha[SWITCH_COUNTDOWN_MAX_LINES] = {0.0f, 0.0f, 0.0f};
		float m_aLastWidth[SWITCH_COUNTDOWN_MAX_LINES] = {0.0f, 0.0f, 0.0f};
		int m_aLastSwitchNumber[SWITCH_COUNTDOWN_MAX_LINES] = {-1, -1, -1};
		bool m_aPositionInitialized[SWITCH_COUNTDOWN_MAX_LINES] = {false, false, false};
		bool m_aAlphaInitialized[SWITCH_COUNTDOWN_MAX_LINES] = {false, false, false};
		bool m_aWasVisible[SWITCH_COUNTDOWN_MAX_LINES] = {false, false, false};
		char m_aaLastText[SWITCH_COUNTDOWN_MAX_LINES][64] = {};

		void Reset()
		{
			for(int i = 0; i < SWITCH_COUNTDOWN_MAX_LINES; ++i)
			{
				m_aTargetX[i] = 0.0f;
				m_aTargetY[i] = 0.0f;
				m_aTargetAlpha[i] = 0.0f;
				m_aLastWidth[i] = 0.0f;
				m_aLastSwitchNumber[i] = -1;
				m_aPositionInitialized[i] = false;
				m_aAlphaInitialized[i] = false;
				m_aWasVisible[i] = false;
				m_aaLastText[i][0] = '\0';
			}
		}
	};
	SHudSwitchCountdownAnimState m_SwitchCountdownAnimState;
	struct SHudSwitchCountdownRingState
	{
		int m_Team = -1;
		int m_Number = 0;
		int m_ClientId = -1;
		int m_Connection = 0;
		int m_TriggerTick = 0;
		int64_t m_EndTick = 0;
		int m_LayoutSlot = 0;
		vec2 m_Position{};
		vec2 m_Velocity{};
		float m_Alpha = 0.0f;
		bool m_Seen = false;
		bool m_Initialized = false;

		void Reset()
		{
			*this = {};
			m_Team = -1;
			m_ClientId = -1;
		}
	};
	std::array<SHudSwitchCountdownRingState, SWITCH_COUNTDOWN_MAX_LINES> m_aSwitchCountdownRings{};
	SHudSwitchCountdownTracker m_SwitchCountdownTracker;
	CQmHookCountdown m_HookCountdownRing;
	struct SHudMediaIslandMuteState
	{
		bool m_Confirmed = false;
		int64_t m_TriggerTick = 0;
		int64_t m_EndTick = 0;
		int64_t m_DurationTicks = 0;

		void Reset()
		{
			*this = {};
		}
	};
	SHudMediaIslandMuteState m_MediaIslandMuteState;
	std::vector<SUiLayoutChild> m_vLocalTimeLayoutChildrenScratch;

	void RenderCursor();

	void RenderTextInfo();
	void RenderFrozenHud();
	void RenderSwapCountdown();
	void RenderSwitchCountdowns();
	void UpdateSwitchCountdownTracker();
	bool HasActiveSwitchCountdown() const;
	bool BuildSwitchCountdownSummary(char *pBuf, size_t BufSize) const;
	void ResetSwitchCountdownRings();
	void RenderFollowSwitchCountdowns();
	void ResetHookCountdownRing();
	void UpdateHookCountdownTracker();
	void RenderFollowHookCountdown();
	void RenderDummyMiniMap();
	bool GetDummyMiniMapRect(float &X, float &Y, float &W, float &H) const;
	void RenderConnectionWarning();
	void RenderTeambalanceWarning();

	qm_hud::SBarLayout BarLayout() const;
	void PrepareAmmoHealthAndArmorQuads();
	void RenderAmmoHealthAndArmor(const CNetObj_Character *pCharacter);

	void PreparePlayerStateQuads();
	void RenderPlayerState(int ClientId);
	void RenderPlayerStateCore(const class CCharacterCore &Character, const struct CNetObj_Character &Player, int AnimClientId, bool FastPracticeParticipant, bool HasExtendedDisplayInfo, uint32_t ExtendedFlags, int ExtendedJumps, int CurrentTick);
	void EnsureMediaIslandFrameCache() const;
	bool HasVisibleMediaIsland() const;
	bool HasIncomingSwapSlice() const;
	float GetTopIslandAvoidanceRight() const;
	bool PrepareMediaIslandBlur();
	void RenderMediaIsland(bool HideLyrics);
	void UpdateIslandIdle(bool Unobstructed, bool MediaChanged);
	qm_finish_summary::CSurface m_FinishSummarySurface;
	void RenderLyricsIsland(bool HideLyrics);
	void RenderAttachedIslands(const QmIslandMessages::SMessage &Message);
	void RenderPracticeIsland(const SHudPracticeIslandText &Text, const CUIRect &Anchor, bool FollowWidth);
	CQmBadgeGeometry m_QqIcon{EQmBadgeGeometry::QQ};
	CHudIslandGlow m_IslandGlow;
	SHudIslandGlow UpdateIslandGlow(int64_t Now, bool TrackChanged, uint64_t FinishId);
	SQmIslandMessageMotion m_MessageMotion;
	bool m_MessageSurfaceDrawn = false;
	SQmLyricsIslandVisibility m_LyricsVisibility;
	CUIRect m_LyricsIslandAnchor{};
	bool m_LyricsIslandAnchorValid = false;

	int m_LastSpectatorCountTick;
	void RenderSpectatorCount();
	void RenderDummyActions();
	void RenderMovementInformation();
	void RenderJumpHint();
	void RenderMapProgressBar();
	QmHudMapProgress::ESurface MapProgressSurface() const;

	void ResetMovementLabels();
	void DrawMovementValue(qm_hud::SMovementValue &Label, float FontSize, float Value, const ColorRGBA &Color, float RightX, float Y);

	class CMovementInformation
	{
	public:
		vec2 m_Pos{};
		vec2 m_Speed{};
		float m_Angle = 0.0f;
	};
	CMovementInformation GetMovementInformation(int ClientId, int Conn, qm_hud::SMovementFields Fields) const;
	qm_hud::SView PlayerView(bool ReplayView) const;

	void RenderGameTimer();
	void RenderPauseNotification();
	void RenderSuddenDeath();

	void RenderScoreHud();
	int m_LastLocalClientId = -1;
	// 上一帧实际画出的比分条宽度；HUD 编辑器选框按它伸缩，首帧未测量时退回旧宽度。
	float m_ScoreHudEditorWidth = 0.0f;

	void RenderSpectatorHud();
	void RenderWarmupTimer();
	void RenderLocalTime(float x);
	float RenderLegacyMediaInfoAt(float AnchorX, float CenterY);
	void RenderLegacyMediaInfo();
	bool GetLegacyMediaInfoAnchor(float &AnchorX, float &CenterY) const;

	static constexpr float MOVEMENT_INFORMATION_LINE_HEIGHT = 8.0f;

public:
	CHud();
	int Sizeof() const override { return sizeof(*this); }

	void ResetHudContainers();
	void OnWindowResize() override;
	void OnReset() override;
	void OnRender() override;
	void OnInit() override;
	void OnShutdown() override;
	void OnNewSnapshot() override;
	void OnRelease() override;

	// DDRace

	void OnMessage(int MsgType, void *pRawMsg) override;
	void HandleSpamProtectionMessage(const char *pMessage);
	const CUIRect &FrozenHudRect() const { return m_FrozenHudRect; }
	void RenderNinjaBarPos(float x, float y, float Width, float Height, float Progress, float Alpha = 1.0f);
	void RenderProgressBarWithTee(const CUIRect &BarRect, float Progress, const ColorRGBA &FillColor, int TeeClientId, bool AnimateTee, int Corners);
	void RenderProgressBar(const CUIRect &BarRect, float Progress, const ColorRGBA &FillColor, int Corners = IGraphics::CORNER_ALL);

private:
	void RenderRecord();
	void RenderDDRaceEffects();
	CQmGoresDrownTracker::CBoardRanking m_GoresBoardRanking;
	std::array<scoreboard_score::CDecimalText, CQmGoresDrownTracker::CBoardRanking::MAX_ROWS> m_aDrownCounts;
	QmGoresRelativeProgress::CPanelSummary m_GoresPanelSummary;
	scoreboard_score::CDecimalText m_aProgressCounts[2];
	void RenderGoresDrownBoard();
	void RenderGoresRelativeProgress();
	float m_TimeCpDiff;
	float m_aPlayerRecord[NUM_DUMMIES];
	float m_FinishTimeDiff;
	int m_DDRaceTime;
	int m_FinishTimeLastReceivedTick;
	int m_TimeCpLastReceivedTick;
	bool m_ShowFinishTime;

	inline float GetMovementInformationBoxHeight();

	// Quad Offsets
	int m_aHealthOffset[2];
	int m_aArmorOffset[2];
	int m_SixupGrenadeOffset;
	int m_aCursorOffset[NUM_WEAPONS];
	int m_FlagOffset;
	int m_AirjumpOffset;
	int m_aWeaponOffset[NUM_WEAPONS];
	vec2 m_aWeaponHudSize[NUM_WEAPONS];
	qm_hud_weapon_bar::CAnimation m_WeaponBarAnim;
	int m_EndlessJumpOffset;
	int m_EndlessHookOffset;
	int m_JetpackOffset;
	int m_TeleportGrenadeOffset;
	int m_TeleportGunOffset;
	int m_TeleportLaserOffset;
	int m_SoloOffset;
	int m_CollisionDisabledOffset;
	int m_HookHitDisabledOffset;
	int m_HammerHitDisabledOffset;
	int m_GunHitDisabledOffset;
	int m_ShotgunHitDisabledOffset;
	int m_GrenadeHitDisabledOffset;
	int m_LaserHitDisabledOffset;
	int m_DeepFrozenOffset;
	int m_LiveFrozenOffset;
	int m_DummyHammerOffset;
	int m_DummyCopyOffset;
	int m_PracticeModeOffset;
	int m_Team0ModeOffset;
	int m_LockModeOffset;

	bool m_MovementInfoBoxValid = false;
	float m_MovementInfoBoxX = 0.0f;
	float m_MovementInfoBoxY = 0.0f;
	float m_MovementInfoBoxW = 0.0f;
	float m_MovementInfoBoxH = 0.0f;
	CUIRect m_MediaIslandLastVisibleRect{};
	bool m_MediaIslandLastVisibleRectValid = false;
	bool m_LegacyMediaInfoRendered = false;
	std::array<QmHudMapProgress::CProgressState, NUM_DUMMIES> m_aIslandMapProgress;
	std::array<QmHudMapProgress::CProgressState, NUM_DUMMIES> m_aMapProgress;
};

#endif
