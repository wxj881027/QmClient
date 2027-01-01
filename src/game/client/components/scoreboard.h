/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_SCOREBOARD_H
#define GAME_CLIENT_COMPONENTS_SCOREBOARD_H

#include <base/math.h>
#include <base/time.h>

#include <engine/console.h>
#include <engine/graphics.h>
#include <engine/shared/protocol.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/axiom_scores_data.h>
#include <game/client/components/qmclient/bestclient_detection.h>
#include <game/client/components/qmclient/media_cover_spin.h>
#include <game/client/components/qmclient/scoreboard_media_controls.h>
#include <game/client/components/qmclient/scoreboard_score_format.h>
#include <game/client/components/qmclient/scoreboard_team_modes.h>
#include <game/client/ui.h>
#include <game/client/ui_rect.h>
#include <game/client/ui_scrollregion.h>
#include <game/teamscore.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <vector>

struct SScoreboardRowRenderDetail
{
	bool m_FullTee = true;
	bool m_ShowClientBrand = true;
	bool m_ShowClan = true;
	bool m_ShowCountry = true;
};

struct SScoreboardTeamLabelLayout
{
	float m_X;
	float m_Y;
	float m_IconY;
	float m_RowSpacing;
};

constexpr float SCOREBOARD_TEAM_MODE_ICON_SIZE = 12.0f;

constexpr SScoreboardRowRenderDetail ResolveScoreboardRowRenderDetail()
{
	return {};
}

constexpr SScoreboardTeamLabelLayout ResolveScoreboardTeamLabelLayout(float RowX, float RowY, float RowHeight, float Spacing, float TeamFontSize, float TeamIconSize, bool EndsDDTeam)
{
	const float ContentHeight = TeamIconSize > TeamFontSize ? TeamIconSize : TeamFontSize;
	const float RowSpacing = EndsDDTeam && ContentHeight > Spacing ? ContentHeight : Spacing;
	const float ContentY = RowY + RowHeight;
	return {
		RowX + 5.0f,
		ContentY + (RowSpacing - TeamFontSize) / 2.0f,
		ContentY + (RowSpacing - TeamIconSize) / 2.0f,
		RowSpacing,
	};
}

constexpr float ScoreboardRowsHeight(int NumRows, int NumTeamLabels, int NumTeamModeLabels, float LineHeight, float Spacing, float TeamFontSize, float TeamModeIconSize)
{
	if(NumRows <= 0)
		return 0.0f;
	const int ClampedTeamLabels = NumTeamLabels < 0 ? 0 : (NumTeamLabels > NumRows ? NumRows : NumTeamLabels);
	const int ClampedTeamModeLabels = NumTeamModeLabels < 0 ? 0 : (NumTeamModeLabels > ClampedTeamLabels ? ClampedTeamLabels : NumTeamModeLabels);
	const float TextSpacing = ResolveScoreboardTeamLabelLayout(0.0f, 0.0f, LineHeight, Spacing, TeamFontSize, 0.0f, true).m_RowSpacing;
	const float IconSpacing = ResolveScoreboardTeamLabelLayout(0.0f, 0.0f, LineHeight, Spacing, TeamFontSize, TeamModeIconSize, true).m_RowSpacing;
	return NumRows * LineHeight + (NumRows - ClampedTeamLabels) * Spacing +
	       (ClampedTeamLabels - ClampedTeamModeLabels) * TextSpacing + ClampedTeamModeLabels * IconSpacing;
}

constexpr float ScoreboardRowsVerticalScale(float AvailableHeight, int NumRows, int NumTeamLabels, int NumTeamModeLabels, float LineHeight, float Spacing, float TeamFontSize, float TeamModeIconSize)
{
	if(NumRows <= 0)
		return 1.0f;
	if(AvailableHeight <= 0.0f)
		return 0.0f;
	const int ClampedTeamLabels = NumTeamLabels < 0 ? 0 : (NumTeamLabels > NumRows ? NumRows : NumTeamLabels);
	const int ClampedTeamModeLabels = NumTeamModeLabels < 0 ? 0 : (NumTeamModeLabels > ClampedTeamLabels ? ClampedTeamLabels : NumTeamModeLabels);
	const int TextOnlyTeamLabels = ClampedTeamLabels - ClampedTeamModeLabels;
	const int RowsWithoutTeamLabels = NumRows - ClampedTeamLabels;
	const float TeamTextSpacing = TeamFontSize > Spacing ? TeamFontSize : Spacing;
	const float TeamModeSpacing = TeamModeIconSize > TeamTextSpacing ? TeamModeIconSize : TeamTextSpacing;
	// 图标与文字随玩家行一起缩放，高度预算必须使用同一比例。
	const float RequiredHeight = NumRows * LineHeight + RowsWithoutTeamLabels * Spacing + TextOnlyTeamLabels * TeamTextSpacing + ClampedTeamModeLabels * TeamModeSpacing;
	if(RequiredHeight <= AvailableHeight)
		return 1.0f;
	return AvailableHeight / RequiredHeight;
}

inline constexpr float QmScoreboardRowsBottomMargin = 5.0f;

constexpr CUIRect ScoreboardPlayerRowsRect(CUIRect Column, float HeadlineHeight)
{
	const float HeaderHeight = std::max(0.0f, std::min(HeadlineHeight, Column.h));
	return {Column.x, Column.y + HeaderHeight, Column.w, std::max(0.0f, Column.h - HeaderHeight - QmScoreboardRowsBottomMargin)};
}

constexpr CUIRect ScoreboardDeadTeeRect(CUIRect Row, float TeeX, float TeeWidth, float PreferredSize)
{
	const float Size = std::max(0.0f, std::min(PreferredSize, std::min(TeeWidth, Row.h)));
	return {TeeX + (TeeWidth - Size) / 2.0f, Row.y + (Row.h - Size) / 2.0f, Size, Size};
}

// 滚动模式只在非队伍玩法且人数超过固定可视行数时生效。
constexpr bool ScoreboardScrollModeEnabled(bool IsTeamPlay, bool ConfigEnabled, int NumPlayers)
{
	return !IsTeamPlay && ConfigEnabled && NumPlayers > 16;
}

// 滚动条只在当前帧仍可交互且确实存在可滚动内容时绘制。
constexpr bool ScoreboardScrollbarVisible(bool ScrollMode, bool Interactive, bool ConfigEnabled, int ScrollMaxStart)
{
	return ScrollMode && Interactive && ConfigEnabled && ScrollMaxStart > 0;
}

// 标题计分时间沿用计分板内容的统一淡出透明度。
constexpr ColorRGBA ScoreboardTitleTimeColor(float ContentAlpha)
{
	return ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f).WithMultipliedAlpha(ContentAlpha);
}

inline constexpr float QmScoreboardMinTitleFontSize = 10.0f;
inline constexpr float QmScoreboardTitleFitMargin = 1.0f;

struct SScoreboardTitleFit
{
	float m_FontSize;
	bool m_EllipsisAtEnd;
};

struct SScoreboardTitleLabelStyle
{
	bool m_DisallowNewline;
	bool m_StopAtEnd;
	bool m_EllipsisAtEnd;
};

// 标题先等比缩字号，缩到下限仍放不下时才启用省略号；调用方必须同时禁止软折行
// （STOP_AT_END），否则动画中的逐帧宽度变化会在“刚好放得下 / 需要折行”之间反复切换。
inline SScoreboardTitleFit ResolveScoreboardTitleFit(float PreferredFontSize, float MinimumFontSize, float TextWidth, float AvailableWidth)
{
	const float FontSize = QmFitSingleLineFontSize(PreferredFontSize, MinimumFontSize, TextWidth, AvailableWidth);
	const bool Ellipsis = PreferredFontSize > 0.0f && TextWidth > 0.0f && AvailableWidth > 0.0f &&
			      TextWidth * (FontSize / PreferredFontSize) > AvailableWidth + 0.01f;
	return {FontSize, Ellipsis};
}

// 只有真正禁止软折行才能保证单行：DISALLOW_NEWLINE 只拦显式 '\n'，
// 文本渲染器仍会按词宽调用 StartNewLine，所以必须同时打开 STOP_AT_END。
inline SScoreboardTitleLabelStyle ResolveScoreboardTitleLabelStyle(const SScoreboardTitleFit &Fit)
{
	return {true, true, Fit.m_EllipsisAtEnd};
}

inline void DrawScoreboardTitleLabel(CUi &Ui, const CUIRect &Label, const char *pTitle, float FontSize, int Align, bool Subpixel)
{
	if(Label.w <= 1.0f || Label.h <= 0.0f)
		return;
	const CUiScopedFloatFontSize FloatFontSize(Ui.TextRender(), Subpixel);
	const CUiScopedSubpixelText SubpixelText(Ui.TextRender(), Subpixel);
	// 给整像素字号留一点宽度余量，避免停止排版时裁掉最后一字。
	const float FitWidth = std::max(0.0f, Label.w - QmScoreboardTitleFitMargin);
	const SScoreboardTitleFit Fit = ResolveScoreboardTitleFit(FontSize, QmScoreboardMinTitleFontSize, Ui.TextRender()->TextWidth(FontSize, pTitle), FitWidth);
	const SScoreboardTitleLabelStyle Style = ResolveScoreboardTitleLabelStyle(Fit);
	SLabelProperties Props;
	Props.m_MaxWidth = Label.w;
	Props.m_DisallowNewline = Style.m_DisallowNewline;
	Props.m_StopAtEnd = Style.m_StopAtEnd;
	Props.m_EllipsisAtEnd = Style.m_EllipsisAtEnd;
	// 字号已确定，DoLabel 沿用同一档字号与省略规则。
	Props.m_EnableWidthCheck = false;
	Props.m_MinimumFontSize = Fit.m_FontSize;
	Ui.DoLabel(&Label, pTitle, Fit.m_FontSize, Align, Props);
}

enum class EScoreboardEntranceAction
{
	NONE,
	INTERRUPT,
	REPLAY,
};

// 关闭途中重开时面板仍可见：给弹跳轨道一次轻量打断脉冲，但不重播文字错峰
// 与国旗入场，避免整块“关闭又打开”；只有上一轮完全收干净才重播完整入场。
inline constexpr EScoreboardEntranceAction ResolveScoreboardEntranceAction(bool FreshOpen, bool PanelStillOnScreen)
{
	if(!FreshOpen)
		return EScoreboardEntranceAction::NONE;
	return PanelStillOnScreen ? EScoreboardEntranceAction::INTERRUPT : EScoreboardEntranceAction::REPLAY;
}

// 完整重播从 0.88 起步；打断回弹只压到 0.95，并且取 min 而不是乘系数，
// 连续快速按 Tab 不会把面板越缩越深。
inline constexpr float SCOREBOARD_POP_START_SCALE = 0.88f;
inline constexpr float SCOREBOARD_POP_INTERRUPT_SCALE = 0.95f;
inline float ResolveScoreboardPopStartScale(EScoreboardEntranceAction Action, float CurrentScale)
{
	switch(Action)
	{
	case EScoreboardEntranceAction::REPLAY:
		return SCOREBOARD_POP_START_SCALE;
	case EScoreboardEntranceAction::INTERRUPT:
		return std::min(CurrentScale, SCOREBOARD_POP_INTERRUPT_SCALE);
	case EScoreboardEntranceAction::NONE:
		break;
	}
	return CurrentScale;
}

inline CUIRect ScoreboardSoundInfoRect(const CUIRect &Screen, const CUIRect &Anchor, float Width, float Height, float OffsetX)
{
	constexpr float ScreenMargin = 5.0f;
	constexpr float AnchorGap = 8.0f;
	const float MinX = Screen.x + ScreenMargin;
	const float MinY = Screen.y + ScreenMargin;
	const float MaxX = Screen.x + Screen.w - Width - ScreenMargin;
	const float MaxY = Screen.y + Screen.h - Height - ScreenMargin;
	if(MaxX < MinX || MaxY < MinY)
		return {};

	float X = Anchor.x + Anchor.w + AnchorGap + OffsetX;
	if(X > MaxX)
		X = Anchor.x - Width - AnchorGap;
	const float Y = Anchor.y + (Anchor.h - Height) * 0.5f;
	return {std::clamp(X, MinX, MaxX), std::clamp(Y, MinY, MaxY), Width, Height};
}

// 玩家按原客户端编号顺序预热。只复用名单，不跳过限流、过期检查和请求重试。
class CScoreboardQueryRoster
{
	uint64_t m_Revision = 0;
	bool m_Valid = false;
	std::array<int, MAX_CLIENTS> m_aIds{};
	int m_Count = 0;

public:
	void Invalidate() { m_Valid = false; }

	template<typename TPlayers, typename TVisible>
	std::span<const int> Select(uint64_t Revision, bool Published, const TPlayers &Players, int Budget, TVisible Visible)
	{
		if(!m_Valid || !Published || m_Revision != Revision)
		{
			m_Count = 0;
			for(const int Id : Players)
				if(Visible(Id))
					m_aIds[m_Count++] = Id;
			m_Revision = Revision;
			m_Valid = Published;
		}
		return {m_aIds.data(), static_cast<size_t>(std::clamp(Budget, 0, m_Count))};
	}
};

// 一块物理分栏只保存纵向几何。横向位置、裁剪、颜色、动画和命中测试使用本次视口。
class CScoreboardColumnLayout
{
public:
	struct SSettings
	{
		float m_Y;
		float m_LineHeight;
		float m_Spacing;
		float m_LabelSpacing;
		float m_IconSpacing;
		float m_BottomPadding;
		bool operator==(const SSettings &) const = default;
	};
	struct SRow
	{
		float m_Y;
		float m_Height;
	};
	struct SBand
	{
		float m_Y;
		float m_Height;
		int m_Team;
		int m_Previous;
		int m_Next;
	};

	bool Prepare(const CScoreboardPlayerRowPlan &Plan, int Team, int First, int End, SSettings Settings)
	{
		const SKey Key{Plan.LayoutRevision(), Team, First, End, Settings};
		if(m_Key == Key)
			return false;

		m_vRows.resize(End - First);
		m_vBands.clear();
		float Y = Settings.m_Y;
		float BandTop = Y;
		int Previous = TEAM_FLOCK;
		for(int i = First; i < End; ++i)
		{
			const auto &Entry = Plan.Row(i);
			const float Spacing = Entry.m_HasIcons ? Settings.m_IconSpacing : Entry.m_EndsTeam ? Settings.m_LabelSpacing :
													     Settings.m_Spacing;
			const bool Last = i + 1 == End;
			const float Height = Settings.m_LineHeight + Spacing;
			m_vRows[i - First] = {Y, Height + (Last ? Settings.m_BottomPadding : 0.0f)};
			Y += Height;
			if(Last)
				Y += Settings.m_BottomPadding;

			// 队伍底色沿显示顺序合并，分栏边缘单独收口，不沿用死亡分组前的队尾。
			const int Next = Last ? TEAM_FLOCK : Plan.Row(i + 1).m_DDTeam;
			if(Last || Entry.m_DDTeam != Next)
			{
				if(Entry.m_DDTeam != TEAM_FLOCK)
					m_vBands.push_back({BandTop, Y - BandTop, Entry.m_DDTeam, Previous, Next});
				BandTop = Y;
				Previous = Entry.m_DDTeam;
			}
		}
		m_Key = Key;
		return true;
	}

	const SRow &Row(int Index) const { return m_vRows[Index - m_Key.m_First]; }
	std::span<const SBand> Bands() const { return m_vBands; }

private:
	struct SKey
	{
		uint64_t m_Revision;
		int m_Team;
		int m_First;
		int m_End;
		SSettings m_Settings;
		bool operator==(const SKey &) const = default;
	};
	SKey m_Key{0, -1, 0, 0, {}};
	std::vector<SRow> m_vRows;
	std::vector<SBand> m_vBands;
};

class CScoreboard : public CComponent
{
	struct CScoreboardRenderState;
	struct SRowText
	{
		scoreboard_score::CPlayerLabel<true> m_Label;
		scoreboard_score::CScoreText<64> m_Score;
		scoreboard_score::CDecimalText m_Ping;
		scoreboard_score::CDecimalText m_Statistics;
		scoreboard_score::CLocalizedText<3> m_Team;
		int m_IdWidth = 0;
		char m_aId[16]{};
	};
	SRowText &PrepareRowText(int ClientId, bool Spectator);

	void RenderTitleScore(CUIRect ScoreLabel, int Team, float TitleFontSize);
	void RenderTitle(CUIRect TitleLabel, int Team, const char *pTitle, float TitleFontSize, bool Subpixel);
	void RenderTitleBar(CUIRect TitleBar, int Team, const char *pTitle, bool Subpixel);
	void RenderServerPlayerCount(CUIRect Rect, const char *pText, float TextWidth);
	void RenderGoals(CUIRect Goals);
	void RenderFooter(CUIRect Footer, bool Interactive);
	// 旁观者列表按实测行数/行宽收缩，背景只包住内容；返回实际占用的面板矩形。
	CUIRect RenderSpectators(CUIRect Area, float &CursorY, float Gap);
	void RenderCursorHint(CUIRect Hint, const char *pHint, const char *pKey, float KeyWidth, bool Bound);
	void RenderSoundMuteBar(CUIRect ScoreboardRect);
	void RenderTeamModeIcons(float x, float y, float IconSize, const SQmScoreboardTeamModeState &State, float Alpha);
	void UpdateTeamModeCache();
	void BuildPlayerRowPlans(bool TeamPlay);
	// 分列绘制时用 NumPlayersForSize 固定行密度，短末列不能因实际人数少而放大字号。
	void RenderScoreboard(CUIRect Scoreboard, int Team, int CountStart, int CountEnd, const CScoreboardPlayerRowPlan &Plan, CScoreboardRenderState &State, bool Scroll = false, int NumPlayersForSize = -1);
	void RenderRecordingNotification(float x);
	static CUi::EPopupMenuFunctionResult PopupScoreboard(void *pContext, CUIRect View, bool Active);

	static void ConKeyScoreboard(IConsole::IResult *pResult, void *pUserData);
	static void ConToggleScoreboardCursor(IConsole::IResult *pResult, void *pUserData);

	bool m_Active;
	float m_ServerRecord;
	float m_Visibility;
	float m_OpenTime;
	float m_AnimContentAlpha;
	bool m_PresentationInitialized;
	// 国旗入场重放锚点：记分板由隐藏转为显示的瞬间记录时刻，行内国旗以它作为
	// 入场动画起点，规避名牌国旗持续渲染对 CCountryFlags 重现检测的遮蔽。
	int64_t m_ActiveStartTime = 0;
	bool m_WasActive = false;
	// 入场/出场去抖：IsActive() 的「死亡自动显示」「游戏结束」两个条件由快照派生，
	// 存活时也会偶发一两帧 m_pLocalCharacter 为空。手动开关（Tab）立即生效；
	// 自动条件要连续 2 帧成立才认打开、连续 2 帧不成立才认关闭，
	// 避免入场动画在播放途中被拉回再重放。
	bool m_AutoActiveStable = false;
	int m_AutoOnFrames = 0;
	int m_AutoOffFrames = 0;
	// 内部文本依次出场的已流逝秒数；<0 表示当前不在入场生命周期（关闭/动效关闭）。
	// 起点不是按下 Tab 那一刻，而是「面板弹跳到接近就位」那一帧——面板弹跳期间行已经
	// 被缩放带着长大，若同时淡入，等面板停稳时整列早就满不透明，读作「下方列表瞬间出现」。
	float m_TextEntryElapsedSec = -1.0f;
	// 行入场起点；0 表示还没到起点（此时行保持透明，等面板就位）。
	int64_t m_TextEntryStartTime = 0;
	static constexpr int SOUND_MUTE_BUTTON_COUNT = 9;

	IGraphics::CTextureHandle m_DeadTeeTexture;
	std::array<SQmScoreboardTeamModeState, NUM_DDRACE_TEAMS> m_aCachedTeamModes{};
	std::array<CScoreboardPlayerRowPlan, 2> m_aRowPlans{};
	// 非组队最多三栏，红蓝队各自最多两栏。
	std::array<CScoreboardColumnLayout, 4> m_aColumnLayouts;
	std::array<scoreboard_score::CTeamName, 2> m_aTeamNames{};
	uint64_t m_TitleVisibilityRevision = 0;
	std::array<int, MAX_CLIENTS> m_aSpectators{};
	int m_SpectatorCount = 0;
	std::array<SRowText, MAX_CLIENTS> m_aRowText{};
	scoreboard_score::SLabelScope m_LabelScope{};
	scoreboard_score::CScoreText<128> m_aTitleScore[2];
	scoreboard_score::CLocalizedText<0, 128> m_MixedScore;
	scoreboard_score::CLocalizedText<0, 128> m_MixedSort;
	scoreboard_score::CLocalizedText<2> m_ServerPlayers;
	scoreboard_score::CLocalizedText<1> m_RemainingSpectators;
	uint64_t m_TeamRevision = 0;
	uint64_t m_LockRevision = 0;
	uint64_t m_DeadRevision = 0;
	bool m_RowTeamPlay = false;
	bool m_RowsValid = false;

	// 滚动状态由组件持有，离开滚动模式或释放客户端时复位。
	CScrollRegion m_ScrollRegion;

	std::optional<vec2> m_LastMousePos;
	// 上一帧面板的归一化矩形，手机端点面板外即可关闭。
	CUIRect m_LastPanelNdc{};
	// 手机滚动模式：手指拖动列表时不能同时被当成"点行跟随"，记录按下点与位移。
	bool m_MobileRowPressActive = false;
	bool m_MobileRowDragScroll = false;
	vec2 m_MobileRowPressPos{};
	bool m_MouseUnlocked = false;
	bool m_RenderInteractions = false;
	CQmScoreboardMediaControls m_MediaControls;
	bestclient::CDetection m_BestClient;
	// 底栏媒体条圆形封面的自转（与 HUD 媒体岛共用同一份实现）。
	SQmMediaCoverSpin m_MediaCoverSpin;

	struct SSoundMuteButtonAnimState
	{
		std::array<float, SOUND_MUTE_BUTTON_COUNT> m_aTargetAlpha{};
		std::array<float, SOUND_MUTE_BUTTON_COUNT> m_aTargetScale{};
		std::array<float, SOUND_MUTE_BUTTON_COUNT> m_aTargetOffsetX{};
		std::array<float, SOUND_MUTE_BUTTON_COUNT> m_aTargetReveal{};
		bool m_Initialized = false;

		void Reset()
		{
			m_aTargetAlpha.fill(0.0f);
			m_aTargetScale.fill(1.0f);
			m_aTargetOffsetX.fill(18.0f);
			m_aTargetReveal.fill(0.0f);
			m_Initialized = false;
		}
	} m_SoundMuteButtonAnimState;

	struct SSoundMuteInfoAnimState
	{
		float m_TargetAlpha = 0.0f;
		float m_TargetOffsetX = 14.0f;
		bool m_Initialized = false;
		int m_HoveredButton = -1;

		void Reset()
		{
			m_TargetAlpha = 0.0f;
			m_TargetOffsetX = 14.0f;
			m_Initialized = false;
			m_HoveredButton = -1;
		}
	} m_SoundMuteInfoAnimState;

	void SetUiMousePos(vec2 Pos);
	void LockMouse();

	// 手机端：点行 = 跟随，行尾「…」打开玩家卡（桌面仍是整行点开玩家卡）。
	bool MobileRowTapActive() const;
	// 每行的「…」按钮容器，避免与整行按钮共用同一个 ID。
	std::array<CButtonContainer, MAX_CLIENTS> m_aRowCardButtons;

	class CScoreboardPopupContext : public SPopupMenuId
	{
	public:
		CScoreboard *m_pScoreboard = nullptr;
		CButtonContainer m_FriendAction;
		CButtonContainer m_MuteAction;
		CButtonContainer m_EmoticonAction;
		CButtonContainer m_CopySkinAction;
		// 复制皮肤 ID：把目标皮肤名写入剪贴板，与一键换装的 m_CopySkinAction 并列。
		CButtonContainer m_CopySkinIdAction;
		// 复制玩家名字：把目标玩家名写入剪贴板，行为与 ESC 玩家页的 Copy name 一致。
		CButtonContainer m_CopyNameAction;

		CButtonContainer m_SpectateButton;

		int m_ClientId;
		bool m_IsLocal;
		bool m_IsSpectating;

		static CUi::EPopupMenuFunctionResult Render(void *pContext, CUIRect View, bool Active);
	} m_ScoreboardPopupContext;

	class CMapTitlePopupContext : public SPopupMenuId
	{
	public:
		CScoreboard *m_pScoreboard = nullptr;

		float m_FontSize;

		static CUi::EPopupMenuFunctionResult Render(void *pContext, CUIRect View, bool Active);
	} m_MapTitlePopupContext;
	char m_MapTitleButtonId;

	class CPlayerElement
	{
	public:
		char m_PlayerButtonId;
		char m_SpectatorSecondLineButtonId;
	};
	CPlayerElement m_aPlayers[MAX_CLIENTS];

	// 完赛时间按「秒 + 小数」分块缓存：0.6 服务器带毫秒完赛数据时使用。
	std::array<CCachedText, MAX_CLIENTS> m_aScoreSecondsText;
	std::array<CCachedText, MAX_CLIENTS> m_aScoreMillisText;
	std::array<char, MAX_CLIENTS> m_aScoreTooltipIds{};
	std::array<char, MAX_CLIENTS> m_aPlaytimeTooltipIds{};

	// 本帧解析出的 Axiom 积分模式（NONE 表示当前服务器不是 Axiom 积分服）。
	// 每帧在 OnRender 开头刷新一次，渲染期由 HasQmAxiomScoreMode / QmAxiomScorePoints 复用。
	EQmAxiomMode m_QmAxiomScoreModeFrame = EQmAxiomMode::NONE;
	CScoreboardQueryRoster m_AxiomRoster;
	bool m_QmAxiomScoreModeFrameValid = false;

	void UpdateQmAxiomScoreMode();
	bool HasQmAxiomScoreMode();
	const char *QmAxiomScorePoints(int ClientId, bool Visible, scoreboard_score::CDecimalText &Text) const;

public:
	CScoreboard();
	int Sizeof() const override { return sizeof(*this); }
	static bool ShouldAutoShowOnDeath(bool ConfigEnabled, bool HasLocalInfo, bool Spectating, bool GamePaused, bool HasLocalCharacter)
	{
		return ConfigEnabled && HasLocalInfo && !Spectating && !GamePaused && !HasLocalCharacter;
	}
	void OnConsoleInit() override;
	void OnInit() override;
	void OnReset() override;
	void OnNewSnapshot() override;
	void OnUpdate() override;
	void OnShutdown() override;
	void OnRender() override;
	void OnRelease() override;
	void OnMessage(int MsgType, void *pRawMsg) override;
	bool OnCursorMove(float x, float y, IInput::ECursorType CursorType) override;
	bool OnInput(const IInput::CEvent &Event) override;

	bool IsActive() const;
	// IsActive() 里由快照派生的那部分（死亡自动显示、游戏结束）；手动开关不在这里。
	bool IsAutoActive() const;
	// 打开/关闭计分板与光标解锁共用的入口：控制台 +scoreboard、手机端点行跟随、
	// 触控层关闭按钮和返回手势都走这里。
	void SetActive(bool Active);
	// 跟随某个玩家：旁观中直接切换目标，非旁观时用 /spec 让服务器把客户端切进旁观。
	// 手机端的「最近 Tee」按钮也复用这套逻辑。
	void SpectatePlayer(int ClientId);
	// 手机端：面板矩形（相对屏幕 0..1），用来判断「点在面板外」。
	CUIRect MobilePanelNdc() const { return m_LastPanelNdc; }
	bool MobilePanelContains(vec2 NdcPos) const;
};

#endif
