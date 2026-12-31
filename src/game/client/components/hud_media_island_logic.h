// 请抬头享受阳光｜日子很好 我很我---------致咩子
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_HUD_MEDIA_ISLAND_LOGIC_H
#define GAME_CLIENT_COMPONENTS_HUD_MEDIA_ISLAND_LOGIC_H

#include <base/system.h>
#include <base/time.h>

#include <engine/client/enums.h>
#include <engine/graphics.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/components/qmclient/collision_position.h>
#include <game/client/components/qmclient/hud_island_glow.h>
#include <game/client/components/tclient/swap_countdown_message.h>
#include <game/client/ui_rect.h>
#include <game/teamscore.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// HUD实际持有的本地显示状态；不改变碰撞层或服务器的开关计时。
struct SHudSwitchCountdownTracker
{
	struct SEntry
	{
		int m_Team = -1;
		int m_Number = 0;
		int m_ClientId = -1;
		int m_Connection = -1;
		int m_TouchTick = 0;
		int64_t m_EndTick = 0;
	};

private:
	// 只有主副角色能触发本地计时。按队号和开关号保留实际触发的记录，离开队伍后仍等原连接过期。
	std::vector<SEntry> m_vEntries;

	auto LowerBound(int Team, int Number) const
	{
		return std::lower_bound(m_vEntries.begin(), m_vEntries.end(), Number, [Team](const SEntry &Entry, int Key) {
			return Entry.m_Team < Team || (Entry.m_Team == Team && Entry.m_Number < Key);
		});
	}

public:
	bool Empty() const { return m_vEntries.empty(); }
	bool TracksTeam(int Team) const
	{
		const auto It = LowerBound(Team, 0);
		return It != m_vEntries.end() && It->m_Team == Team;
	}

	// 仅在本次读取期间借用，下一次触发或删除记录前消费完毕。
	std::span<const SEntry> TeamEntries(int Team) const
	{
		const auto First = LowerBound(Team, 0);
		if(First == m_vEntries.end() || First->m_Team != Team)
			return {};
		return {First, LowerBound(Team, 256)};
	}

	SEntry Entry(int Team, int Number) const
	{
		const auto It = LowerBound(Team, Number);
		return It != m_vEntries.end() && It->m_Team == Team && It->m_Number == Number ? *It : SEntry{};
	}

	bool Track(int Team, int Number, int CurrentTick, int Delay, int TickSpeed, int ClientId, int Connection)
	{
		if(Team < 0 || Team >= NUM_DDRACE_TEAMS || Number <= 0 || Number >= 256 || ClientId < 0 || ClientId >= MAX_CLIENTS ||
			Connection < 0 || Connection >= NUM_DUMMIES || Delay < 0 || TickSpeed <= 0)
			return false;
		const SEntry Next{Team, Number, ClientId, Connection, CurrentTick, static_cast<int64_t>(CurrentTick) + 1 + static_cast<int64_t>(Delay) * TickSpeed};
		const auto It = LowerBound(Team, Number);
		if(It != m_vEntries.end() && It->m_Team == Team && It->m_Number == Number)
			m_vEntries[It - m_vEntries.begin()] = Next;
		else
			m_vEntries.insert(It, Next);
		return true;
	}

	template<typename TExpired>
	void RemoveExpired(TExpired &&Expired)
	{
		std::erase_if(m_vEntries, [&](const SEntry &Entry) {
			return Entry.m_EndTick <= 0 || Expired(Entry.m_Connection, Entry.m_ClientId, Entry.m_EndTick);
		});
	}

	void Reset() { m_vEntries.clear(); }
};

template<typename TCollision>
int QmHudSwitchCountdownMapIndex(TCollision &Collision, vec2 Position)
{
	return QmCollision::CanRoundPosition(Position) ? Collision.GetPureMapIndex(Position) : -1;
}

inline uint64_t QmHudSwitchCountdownSecondsLeft(int64_t EndTick, int CurrentTick, int TickSpeed)
{
	if(TickSpeed <= 0 || EndTick <= CurrentTick)
		return 0;
	const uint64_t Remaining = static_cast<uint64_t>(EndTick) - static_cast<uint64_t>(CurrentTick);
	return Remaining / TickSpeed + (Remaining % TickSpeed != 0);
}
constexpr float QmHudMediaIslandDesignScale = 0.7f;

// 灵动岛基础胶囊高度（设计单位，未乘 DesignScale）。
// hud.cpp 两处 BaseIslandHeight 与状态区图标垂直居中共用此值。
constexpr float QmHudMediaIslandBaseHeight = 16.0f;

constexpr float QmHudMediaIslandScaled(float Value)
{
	return Value * QmHudMediaIslandDesignScale;
}

struct SHudMediaIslandExpansionState
{
	bool m_Expanded = false;
	bool m_LyricsActive = false;
	int64_t m_ExpandUntilTick = 0;
	bool m_StartCapsuleMorph = false;
};

inline SHudMediaIslandExpansionState QmHudMediaIslandUpdateExpansion(
	SHudMediaIslandExpansionState State,
	bool HasMedia,
	bool LyricsActive,
	bool TrackChanged,
	int64_t Now,
	int64_t AutoCollapseTicks)
{
	State.m_StartCapsuleMorph = false;
	if(LyricsActive)
	{
		if(!State.m_Expanded)
		{
			State.m_Expanded = true;
			State.m_StartCapsuleMorph = true;
		}
		State.m_LyricsActive = true;
		State.m_ExpandUntilTick = 0;
		return State;
	}

	if(State.m_LyricsActive)
	{
		State.m_LyricsActive = false;
		if(State.m_Expanded && HasMedia && AutoCollapseTicks > 0)
			State.m_ExpandUntilTick = Now + AutoCollapseTicks;
	}
	if(TrackChanged && HasMedia)
	{
		if(!State.m_Expanded)
		{
			State.m_Expanded = true;
			State.m_StartCapsuleMorph = true;
		}
		State.m_ExpandUntilTick = Now + std::max<int64_t>(0, AutoCollapseTicks);
	}
	if(State.m_Expanded && State.m_ExpandUntilTick > 0 && Now >= State.m_ExpandUntilTick)
	{
		State.m_Expanded = false;
		State.m_ExpandUntilTick = 0;
		State.m_StartCapsuleMorph = true;
	}
	return State;
}

// 歌名/歌手独立于歌词行，未开启常显时按截止时间收起。
inline bool QmHudMediaIslandShouldShowTrackDetails(int64_t Now, int64_t DetailsUntilTick, bool AlwaysShow)
{
	return AlwaysShow || (DetailsUntilTick > 0 && Now < DetailsUntilTick);
}

inline bool QmHudMediaIslandShouldResetMarquee(const char *pPrevious, const char *pCurrent)
{
	return str_comp(pPrevious != nullptr ? pPrevious : "", pCurrent != nullptr ? pCurrent : "") != 0;
}

// SDF 抗锯齿羽化宽度用的「屏幕映射单位 → 物理像素」比例：取 x/y 两个方向里较大的那个，
// 保证非等比拉伸时羽化在较细的方向上也够宽。灵动岛与录制红点共用同一口径。
inline float QmHudMediaIslandScreenPixelSize(float ScreenX0, float ScreenY0, float ScreenX1, float ScreenY1, int ScreenWidth, int ScreenHeight)
{
	return std::max(
		(ScreenX1 - ScreenX0) / (float)std::max(1, ScreenWidth),
		(ScreenY1 - ScreenY0) / (float)std::max(1, ScreenHeight));
}

struct SHudRecordingPresentation
{
	bool m_ShowInfoStack;
	bool m_ShowRecordingText;

	// 内容是否可绘制由当前模式决定，不能借用上一种内容遗留的动画透明度。
	float RecordingTextAlpha(float AnimatedAlpha) const
	{
		return m_ShowRecordingText ? std::clamp(AnimatedAlpha, 0.0f, 1.0f) : 0.0f;
	}
};

inline SHudRecordingPresentation QmHudRecordingPresentation(bool Recording, bool ScoreboardExpanded, bool LocalTime, bool FrozenSummary)
{
	// 计分板展开时录像详情不再独占状态区：它与本地时间/冻结摘要并列显示
	// （本地时间位置见 QmHudInfoStackLines）。录像仍在录时玩家既能看时间也能看时长。
	const bool ShowRecordingText = Recording && ScoreboardExpanded;
	return {LocalTime || FrozenSummary || ShowRecordingText, ShowRecordingText};
}

// 状态区（灵动岛右侧信息栈）的行内容。最多两行：主行放最重要的一条，次行承载
// 剩余条目（用「 · 」拼接）。优先级：本地时间 > 冻结摘要 > 录像状态——本地时间
// 是玩家主动要看的信息，不能被录像详情顶掉；冻结摘要描述对局状态，排在录像之前。
struct SHudInfoStackLines
{
	const char *m_pPrimary = nullptr;
	char m_aSecondary[192] = {};
	bool m_HasSecondary = false;
};

inline SHudInfoStackLines QmHudInfoStackLines(const char *pLocalTime, const char *pFrozenSummary, const char *pRecordingStatus)
{
	SHudInfoStackLines Lines;
	const char *apCandidates[] = {pLocalTime, pFrozenSummary, pRecordingStatus};
	for(const char *pText : apCandidates)
	{
		if(pText == nullptr || pText[0] == '\0')
			continue;
		if(Lines.m_pPrimary == nullptr)
		{
			Lines.m_pPrimary = pText;
			continue;
		}
		if(Lines.m_HasSecondary)
			str_append(Lines.m_aSecondary, " · ", sizeof(Lines.m_aSecondary));
		str_append(Lines.m_aSecondary, pText, sizeof(Lines.m_aSecondary));
		Lines.m_HasSecondary = true;
	}
	return Lines;
}

// 快速练习附岛的两行文本：第一行是标题与练习用时，第二行是命令提示。
// 用时只取 MM:SS（TIME_MINS），不显示百分秒。RowCount 为 0 表示不显示。
struct SHudPracticeIslandText
{
	char m_aPrimary[128] = {};
	char m_aSecondary[192] = {};
	int m_RowCount = 0;
};

inline SHudPracticeIslandText QmHudPracticeIslandText(bool Enabled, bool ShowTimer, int64_t RunCentiseconds,
	const char *pTitle, const char *pCommandPrefix)
{
	SHudPracticeIslandText Text;
	if(!Enabled)
		return Text;

	if(ShowTimer)
	{
		char aTime[32];
		str_time(RunCentiseconds, TIME_MINS, aTime, sizeof(aTime));
		str_format(Text.m_aPrimary, sizeof(Text.m_aPrimary), "%s · %s", pTitle, aTime);
	}
	else
	{
		str_copy(Text.m_aPrimary, pTitle, sizeof(Text.m_aPrimary));
	}
	str_format(Text.m_aSecondary, sizeof(Text.m_aSecondary), "%s/tc /invincible", pCommandPrefix);
	Text.m_RowCount = 2;
	return Text;
}

// 连接质量图标（数据流量语义）在灵动岛状态区的常驻占位几何。
// 图标语义对齐系统状态栏：只要状态区存在（信息栈或录制文本任一渲染路径），
// 图标占位就存在；信息栈文本出现时排在图标右侧。三处布局
// （RenderMediaIsland / GetTopIslandAvoidanceRight / 原版风格计时器状态区）
// 与两处渲染必须共用本几何，避免占位宽度不同源。
struct SHudConnectionSignalSlot
{
	float m_Size;
	float m_Inset; // 图标左缘相对状态区内容起点的额外留白。
	float m_Width; // 状态区布局中图标占位的总宽度（含右侧间隙）。
};

inline SHudConnectionSignalSlot QmHudConnectionSignalSlot()
{
	// 图标与信息栈文本字号解绑：文本在单行/双行间变化，信号图标按
	// 胶囊高度取固定比例（0.7 倍胶囊高），保证放大后的最高档墨迹
	// （1.5×0.5625=0.844 方框字号）完整落在占位方框内，与计时器数字
	// 保持可读的大小关系。原 8.4（半高）经用户反馈偏小。
	constexpr float Size = QmHudMediaIslandScaled(11.2f);
	return {Size, 0.0f, Size + QmHudMediaIslandScaled(1.6f)};
}

// 信号图标的绘制 y：占位方框在胶囊内垂直居中（状态区文本同样按胶囊
// 中心排版，图标与文本共用一条视觉中线）。文字引擎的 TEXTALIGN_MC
// 按字形实高在方框内居中，方框中心即视觉中心，四档天然对称、
// 不需要基线补偿。
// Tier 参数保留（0=NONE 1=LOW 2=MEDIUM 3=HIGH），当前所有档位共用居中位置。
inline float QmHudConnectionSignalIconY(float BoxY, float BoxSize, int Tier)
{
	(void)Tier;
	// 调用方传入 BoxY=IslandY（胶囊顶），方框高 BoxSize < 胶囊高时
	// 下移 (胶囊高-方框高)/2 使其居中；胶囊高与 hud.cpp BaseIslandHeight 同源。
	const float IslandHeight = QmHudMediaIslandScaled(QmHudMediaIslandBaseHeight);
	return BoxY + std::max(0.0f, (IslandHeight - BoxSize) * 0.5f);
}

// 两处录制红点共用 2.4 秒呼吸周期，透明度保持在 65%～95%，不影响布局和显隐条件。
inline float QmHudRecordingDotAlpha(double Seconds)
{
	const double Phase = std::fmod(Seconds, 2.4) / 2.4;
	return static_cast<float>(0.80 + 0.15 * std::cos(Phase * 2.0 * pi));
}

inline float QmHudMediaIslandMarqueeOffset(float TextWidth, float ViewportWidth, float ElapsedSeconds, float Speed = 32.0f)
{
	const float Distance = std::max(0.0f, TextWidth - ViewportWidth);
	if(Distance <= 0.0f || Speed <= 0.0f || ElapsedSeconds <= 0.0f)
		return 0.0f;
	constexpr float StartPauseSeconds = 1.2f;
	constexpr float EndPauseSeconds = 1.0f;
	const float TravelSeconds = Distance / Speed;
	const float CycleSeconds = StartPauseSeconds + TravelSeconds + EndPauseSeconds + TravelSeconds;
	float Time = std::fmod(ElapsedSeconds, CycleSeconds);
	if(Time <= StartPauseSeconds)
		return 0.0f;
	Time -= StartPauseSeconds;
	if(Time <= TravelSeconds)
		return std::clamp(Time * Speed, 0.0f, Distance);
	Time -= TravelSeconds;
	if(Time <= EndPauseSeconds)
		return Distance;
	Time -= EndPauseSeconds;
	return std::clamp(Distance - Time * Speed, 0.0f, Distance);
}

struct SHudMediaIslandTrackInput
{
	const char *m_pTitle = "";
	const char *m_pArtist = "";
	const char *m_pAlbum = "";
	uint64_t m_SessionGeneration = 0;
	uint64_t m_AlbumArtGeneration = 0;
	IGraphics::CTextureHandle m_Cover;
	bool m_HasCover = false;
	int64_t m_DurationMs = 0;
	std::array<ColorRGBA, 3> m_aCoverGradient{};
	bool m_HasCoverGradient = false;
	std::array<ColorRGBA, 7> m_aBarColors{};
	bool m_HasBarColors = false;

	bool HasValidCover() const { return m_HasCover && m_Cover.IsValid() && !m_Cover.IsNullTexture(); }
};

struct SHudMediaIslandTrackSnapshot
{
	char m_aTitle[128] = {};
	char m_aArtist[128] = {};
	char m_aAlbum[128] = {};
	uint64_t m_SessionGeneration = 0;
	uint64_t m_AlbumArtGeneration = 0;
	IGraphics::CTextureHandle m_Cover;
	bool m_HasCover = false;
	int64_t m_DurationMs = 0;
	std::array<ColorRGBA, 3> m_aCoverGradient{};
	bool m_HasCoverGradient = false;
	std::array<ColorRGBA, 7> m_aBarColors{};
	bool m_HasBarColors = false;

	void Reset()
	{
		m_aTitle[0] = '\0';
		m_aArtist[0] = '\0';
		m_aAlbum[0] = '\0';
		m_SessionGeneration = 0;
		m_AlbumArtGeneration = 0;
		m_Cover.Invalidate();
		m_aBarColors = {};
		m_HasBarColors = false;
		m_aCoverGradient = {};
		m_HasCoverGradient = false;
		m_HasCover = false;
		m_DurationMs = 0;
	}

	void SetFrom(const SHudMediaIslandTrackInput &Input)
	{
		str_copy(m_aTitle, Input.m_pTitle != nullptr ? Input.m_pTitle : "", sizeof(m_aTitle));
		str_copy(m_aArtist, Input.m_pArtist != nullptr ? Input.m_pArtist : "", sizeof(m_aArtist));
		str_copy(m_aAlbum, Input.m_pAlbum != nullptr ? Input.m_pAlbum : "", sizeof(m_aAlbum));
		m_aBarColors = Input.m_aBarColors;
		m_HasBarColors = Input.m_HasBarColors;
		m_aCoverGradient = Input.m_aCoverGradient;
		m_HasCoverGradient = Input.m_HasCoverGradient;
		m_SessionGeneration = Input.m_SessionGeneration;
		m_AlbumArtGeneration = Input.m_AlbumArtGeneration;
		m_Cover = Input.m_Cover;
		m_HasCover = Input.HasValidCover();
		m_DurationMs = Input.m_DurationMs;
	}

	void CopyCoverFrom(const SHudMediaIslandTrackSnapshot &Track)
	{
		m_AlbumArtGeneration = Track.m_AlbumArtGeneration;
		m_Cover = Track.m_Cover;
		m_HasCover = Track.m_HasCover;
		m_aCoverGradient = Track.m_aCoverGradient;
		m_HasCoverGradient = Track.m_HasCoverGradient;
		m_aBarColors = Track.m_aBarColors;
		m_HasBarColors = Track.m_HasBarColors;
	}

	bool HasMeaningfulIdentity() const
	{
		return m_aTitle[0] != '\0' || m_aArtist[0] != '\0' || m_aAlbum[0] != '\0';
	}
};

enum class EHudMediaIslandTrackUpdate
{
	NONE,
	FIRST_IDENTITY,
	TRACK_CHANGED,
	COVER_CHANGED,
	COVER_ARRIVED_DURING_FADE,
};

inline bool QmHudMediaIslandShouldRevealTrackDetails(
	EHudMediaIslandTrackUpdate Update,
	bool HadMeaningfulIdentity,
	bool HasMeaningfulIdentity)
{
	return Update == EHudMediaIslandTrackUpdate::TRACK_CHANGED ||
	       (!HadMeaningfulIdentity && HasMeaningfulIdentity);
}

enum class EHudMediaIslandCountdownType
{
	SWAP = 0,
	SWITCH,
	MUTE,
};

enum class EHudMediaIslandMuteMessage
{
	NONE = 0,
	SPAM_BROADCAST,
	REMAINING,
};

struct SHudMediaIslandCountdownInput
{
	EHudMediaIslandCountdownType m_Type = EHudMediaIslandCountdownType::SWAP;
	int m_Id = 0;
	int64_t m_TriggerTick = 0;
	int64_t m_EndTick = 0;
	int64_t m_DurationTicks = 0;
	float m_Progress = 0.0f;
	bool m_Completed = false;
	bool m_SwapOutgoing = false;
};

enum class EQmSwitchCountdownMode
{
	FOLLOW_TEE = 0,
	MEDIA_ISLAND,
	BOTH,
};

inline bool QmHudSwitchCountdownShowsFollowTee(int Mode)
{
	return Mode == static_cast<int>(EQmSwitchCountdownMode::FOLLOW_TEE) ||
	       Mode == static_cast<int>(EQmSwitchCountdownMode::BOTH);
}

inline bool QmHudSwitchCountdownShowsMediaIsland(int Mode)
{
	return Mode == static_cast<int>(EQmSwitchCountdownMode::MEDIA_ISLAND) ||
	       Mode == static_cast<int>(EQmSwitchCountdownMode::BOTH);
}

inline int QmHudSwitchCountdownModeFromLocations(bool FollowTee, bool MediaIsland, int CurrentMode)
{
	if(FollowTee && MediaIsland)
		return static_cast<int>(EQmSwitchCountdownMode::BOTH);
	if(FollowTee)
		return static_cast<int>(EQmSwitchCountdownMode::FOLLOW_TEE);
	if(MediaIsland)
		return static_cast<int>(EQmSwitchCountdownMode::MEDIA_ISLAND);
	return std::clamp(CurrentMode, static_cast<int>(EQmSwitchCountdownMode::FOLLOW_TEE), static_cast<int>(EQmSwitchCountdownMode::BOTH));
}

struct SHudSwitchCountdownEntry
{
	int m_Team = 0;
	int m_Number = 0;
	int m_ClientId = -1;
	int m_Connection = 0;
	int m_TriggerTick = 0;
	int64_t m_EndTick = 0;
	int m_CurrentTick = 0;
};

struct SHudSwitchCountdownSelection
{
	static constexpr int MAX_LINES = 3;
	std::array<SHudSwitchCountdownEntry, MAX_LINES> m_aEntries{};
	int m_Count = 0;

	void AddFollow(const SHudSwitchCountdownEntry &Entry)
	{
		if(Entry.m_ClientId >= 0)
			Insert(Entry, false);
	}

	void AddIsland(int Team, int Number, int TriggerTick, int64_t EndTick, int CurrentTick)
	{
		Insert({Team, Number, -1, 0, TriggerTick, EndTick, CurrentTick}, true);
	}

private:
	void Insert(const SHudSwitchCountdownEntry &Entry, bool Island)
	{
		if(Entry.m_TriggerTick <= 0 || Entry.m_EndTick <= Entry.m_CurrentTick)
			return;

		// 跟随 Tee 时同 tick 优先小队号、小开关号。灵动岛只显示一个队，取升序末尾的大开关号。
		const auto IsNewer = [&](const SHudSwitchCountdownEntry &Other) {
			if(Entry.m_TriggerTick != Other.m_TriggerTick)
				return Entry.m_TriggerTick > Other.m_TriggerTick;
			if(Entry.m_Team != Other.m_Team)
				return Entry.m_Team < Other.m_Team;
			return Island ? Entry.m_Number > Other.m_Number : Entry.m_Number < Other.m_Number;
		};
		int Position = m_Count;
		while(Position > 0 && IsNewer(m_aEntries[Position - 1]))
		{
			if(Position < MAX_LINES)
				m_aEntries[Position] = m_aEntries[Position - 1];
			--Position;
		}
		if(Position < MAX_LINES)
		{
			m_aEntries[Position] = Entry;
			m_Count = std::min(m_Count + 1, MAX_LINES);
		}
	}
};

inline int QmHudSwitchCountdownFollowSide(float TeeX, bool PetVisible, float PetX)
{
	if(PetVisible && PetX < TeeX)
		return 1;
	return -1;
}

inline vec2 QmHudSwitchCountdownFollowTarget(vec2 TeePosition, int Side, int Slot, float Now)
{
	constexpr float BaseOffsetX = 48.0f;
	constexpr float ItemSpacing = 24.0f;
	constexpr float OffsetY = 52.0f;
	constexpr float BobAmount = 4.0f;
	Side = Side < 0 ? -1 : 1;
	Slot = std::max(0, Slot);
	return TeePosition + vec2(
				     Side * (BaseOffsetX + ItemSpacing * Slot),
				     -OffsetY + std::sin(Now / 2.0f) * BobAmount);
}

struct SHudMediaIslandSwapLifecycle
{
	bool m_Visible = false;
	bool m_Completed = false;
	int m_SecondsLeft = 0;
	int64_t m_EndTick = 0;
	int64_t m_DurationTicks = 0;
	float m_Progress = 0.0f;
};

inline SHudMediaIslandSwapLifecycle QmHudMediaIslandSwapLifecycle(int64_t StartTick, int64_t NowTick, int TickSpeed)
{
	SHudMediaIslandSwapLifecycle Lifecycle;
	if(StartTick <= 0 || TickSpeed <= 0 || NowTick < StartTick)
		return Lifecycle;

	constexpr int CountdownSeconds = 30;
	constexpr int ReadyDisplaySeconds = 30;
	const int64_t ElapsedTicks = NowTick - StartTick;
	Lifecycle.m_DurationTicks = static_cast<int64_t>(CountdownSeconds) * TickSpeed;
	Lifecycle.m_EndTick = StartTick + Lifecycle.m_DurationTicks;
	if(ElapsedTicks >= static_cast<int64_t>(CountdownSeconds + ReadyDisplaySeconds) * TickSpeed)
		return Lifecycle;

	Lifecycle.m_Visible = true;
	Lifecycle.m_Completed = ElapsedTicks >= Lifecycle.m_DurationTicks;
	Lifecycle.m_SecondsLeft = Lifecycle.m_Completed ? 0 : CountdownSeconds - static_cast<int>(ElapsedTicks / TickSpeed);
	Lifecycle.m_Progress = Lifecycle.m_Completed ? 0.0f : std::clamp((Lifecycle.m_EndTick - NowTick) / static_cast<float>(Lifecycle.m_DurationTicks), 0.0f, 1.0f);
	return Lifecycle;
}

inline SHudMediaIslandCountdownInput QmHudMediaIslandSwapCountdownInput(int Id, int64_t StartTick, const SHudMediaIslandSwapLifecycle &Lifecycle, bool SwapOutgoing)
{
	return {
		EHudMediaIslandCountdownType::SWAP,
		Id,
		StartTick,
		Lifecycle.m_EndTick,
		Lifecycle.m_DurationTicks,
		Lifecycle.m_Progress,
		Lifecycle.m_Completed,
		SwapOutgoing};
}

inline bool QmHudMediaIslandSwapVisibleForConnection(int SwapConnection, int ActiveConnection)
{
	return SwapConnection >= 0 && ActiveConnection >= 0 && SwapConnection == ActiveConnection;
}

inline std::optional<SHudMediaIslandCountdownInput> QmHudMediaIslandVisibleSwap(const SSwapCountdownState &Swap, int Dummy, int Tick, int TickSpeed)
{
	const auto Id = QmSwapCountdownDisplayId(Swap.m_InstanceId, Dummy);
	const auto Lifecycle = QmHudMediaIslandSwapLifecycle(Swap.m_StartTick, Tick, TickSpeed);
	if(!Id || !Lifecycle.m_Visible)
		return std::nullopt;
	return QmHudMediaIslandSwapCountdownInput(*Id, Swap.m_StartTick, Lifecycle, Swap.m_Outgoing);
}

struct SHudMediaIslandSwapSelection
{
	int m_Count = 0;
	int m_IncomingIndex = -1;
};

template<size_t N>
inline SHudMediaIslandSwapSelection QmHudMediaIslandCollectSwaps(const std::vector<SSwapCountdownState> &vSwaps, int Dummy, int Tick, float IntraTick, int TickSpeed, std::array<SHudMediaIslandCountdownInput, N> &aInputs)
{
	SHudMediaIslandSwapSelection Result;
	if(vSwaps.empty() || TickSpeed <= 0)
		return Result;

	const double ExactTick = static_cast<double>(Tick) + std::clamp(static_cast<double>(IntraTick), 0.0, 1.0);
	float Remaining = 10.0f;
	for(size_t i = 0; i < vSwaps.size(); ++i)
	{
		const auto Input = QmHudMediaIslandVisibleSwap(vSwaps[i], Dummy, Tick, TickSpeed);
		if(!Input)
			continue;
		if(Result.m_Count < (int)aInputs.size())
			aInputs[Result.m_Count++] = *Input;

		// 卫星满位后仍要从所有收到的请求中选最早到期的一条，到期时间相同则取后一条。
		const float Seconds = static_cast<float>((static_cast<double>(Input->m_EndTick) - ExactTick) / static_cast<double>(TickSpeed));
		if(!Input->m_SwapOutgoing && !Input->m_Completed && Seconds >= 0.0f && Seconds <= Remaining)
		{
			Result.m_IncomingIndex = static_cast<int>(i);
			Remaining = Seconds;
		}
	}
	return Result;
}

inline bool QmHudMediaIslandShouldShowTeam(bool ShowTeam, bool EntitiesDDRace, int Team)
{
	return ShowTeam && EntitiesDDRace && Team > 0;
}

// 无媒体或队伍内容时，倒计时直接依附计时器；计时器隐藏时才保留独立载体。
inline bool QmHudMediaIslandShouldReserveMainCapsule(bool HasMediaState, bool HasOtherMainContent, bool HasCountdownSatellite, bool HasTimer)
{
	return HasMediaState || HasOtherMainContent || (HasCountdownSatellite && !HasTimer);
}

struct SHudMediaIslandTimerAnchor
{
	float m_TimerX;
	float m_MainX;
};

inline SHudMediaIslandTimerAnchor QmHudMediaIslandAnchorTimer(float CenterX, float TimerWidth, float MainWidth, float MainGap)
{
	const float TimerX = CenterX - TimerWidth * 0.5f;
	return {TimerX, TimerX - MainWidth - MainGap};
}

inline CUIRect QmHudMediaIslandEditorTransformRect(const CUIRect &AnchorRect)
{
	// 变换原点位于时间中心；无时间时使用主胶囊中心，附岛不参与定位。
	constexpr float AnchorSize = QmHudMediaIslandScaled(QmHudMediaIslandBaseHeight);
	return {AnchorRect.x + AnchorRect.w * 0.5f, AnchorRect.y, AnchorSize, AnchorSize};
}

struct SHudMediaIslandTimerRowLayout
{
	float m_RaceY = 0.0f;
	float m_RaceH = 0.0f;
	float m_CheckpointY = 0.0f;
	float m_CheckpointH = 0.0f;
};

inline SHudMediaIslandTimerRowLayout QmHudMediaIslandTimerRows(float BoxY, float BoxH, bool HasSecondaryLine)
{
	BoxH = std::max(0.0f, BoxH);
	// 主时间固定使用同一行，避免 CP 提示显隐时位置和字号跳变。
	const float TopMargin = BoxH * 0.10f;
	const float RaceH = BoxH * 0.60f;
	if(!HasSecondaryLine)
		return {BoxY + TopMargin, RaceH, BoxY + BoxH, 0.0f};

	const float SecondaryY = BoxY + BoxH * 0.70f;
	return {BoxY + TopMargin, RaceH, SecondaryY, BoxH - TopMargin - RaceH};
}

struct SHudMediaIslandSwapRows
{
	int m_InlineSwapCount = 0;
	int m_BottomSwapCount = 0;
	int m_BottomLineCount = 0;
	int m_LyricsLineIndex = -1;
};

inline SHudMediaIslandSwapRows QmHudMediaIslandSwapRows(int IncomingSwapCount, bool HasRaceTimer, bool ShowLyrics, int LyricsLineCount = 1)
{
	SHudMediaIslandSwapRows Result;
	IncomingSwapCount = std::max(0, IncomingSwapCount);
	Result.m_InlineSwapCount = HasRaceTimer && IncomingSwapCount > 0 ? 1 : 0;
	Result.m_BottomSwapCount = IncomingSwapCount - Result.m_InlineSwapCount;
	Result.m_LyricsLineIndex = ShowLyrics ? Result.m_BottomSwapCount : -1;
	Result.m_BottomLineCount = Result.m_BottomSwapCount + (ShowLyrics ? std::clamp(LyricsLineCount, 1, 2) : 0);
	return Result;
}

struct SHudMediaIslandInfoStackLayout
{
	float m_TopCenterY = 0.0f;
	float m_BottomCenterY = 0.0f;
};

inline SHudMediaIslandInfoStackLayout QmHudMediaIslandMirroredInfoStack(float IslandY, float IslandHeight, float TextHeight, float TextGap)
{
	const float MidY = IslandY + std::max(0.0f, IslandHeight) * 0.5f;
	const float CenterOffset = (std::max(0.0f, TextHeight) + std::max(0.0f, TextGap)) * 0.5f;
	return {MidY - CenterOffset, MidY + CenterOffset};
}

struct SHudMediaIslandWaveformClock
{
	int64_t m_LastTick = 0;
	int64_t m_Tick = 0;
	bool m_Initialized = false;
	bool m_UsesVideoClock = false;

	int64_t Update(int64_t RealTick, int64_t VideoTick, bool UseVideoClock)
	{
		const int64_t Now = UseVideoClock ? VideoTick : RealTick;
		if(!m_Initialized)
			m_Tick = Now;
		else if(m_UsesVideoClock == UseVideoClock && Now >= m_LastTick)
			m_Tick += Now - m_LastTick;

		// 切换时间源时只重设采样基准，保留波形相位与暂停收拢的进度。
		m_LastTick = Now;
		m_UsesVideoClock = UseVideoClock;
		m_Initialized = true;
		return m_Tick;
	}

	void Reset()
	{
		*this = {};
	}
};

inline ColorRGBA QmHudMediaIslandWaveBarColor(const std::array<ColorRGBA, 3> &aStops, bool HasGradient, int BarIndex, int BarCount, float NormalizedHeight, float Alpha)
{
	constexpr std::array<ColorRGBA, 3> aFallback = {{{0.84f, 0.92f, 1.0f}, {0.92f, 0.96f, 1.0f}, {0.88f, 0.95f, 1.0f}}};
	const auto &aColors = HasGradient ? aStops : aFallback;
	const float Position = BarCount > 1 ? 2.0f * std::clamp(BarIndex, 0, BarCount - 1) / (BarCount - 1) : 1.0f;
	const int Left = Position < 1.0f ? 0 : 1;
	ColorRGBA From = aColors[Left];
	ColorRGBA To = aColors[Left + 1];
	ColorRGBA Color;
	for(int Channel = 0; Channel < 3; ++Channel)
		Color[Channel] = std::clamp(mix(From[Channel], To[Channel], Position - Left) + 0.06f * NormalizedHeight, 0.0f, 1.0f);
	return Color.WithAlpha(Alpha);
}

inline ColorRGBA QmHudMediaIslandWaveBarColor(const std::array<ColorRGBA, 3> &aStops, bool HasGradient,
	const std::array<ColorRGBA, 7> &aBarColors, bool HasBarColors, int BarIndex, int BarCount, float NormalizedHeight, float Alpha)
{
	if(!HasBarColors)
		return QmHudMediaIslandWaveBarColor(aStops, HasGradient, BarIndex, BarCount, NormalizedHeight, Alpha);
	const auto &Color = aBarColors[std::clamp(BarIndex, 0, 6)];
	const float Luma = 0.2126f * Color.r + 0.7152f * Color.g + 0.0722f * Color.b;
	const float Pulse = 0.035f * std::clamp(NormalizedHeight, 0.0f, 1.0f);
	const float Gain = std::min(1.0f + Pulse / std::max(Luma, 0.035f),
		1.0f / std::max({Color.r, Color.g, Color.b, 0.001f}));
	const float Lift = std::clamp(Pulse - Luma * (Gain - 1.0f), 0.0f, Pulse);
	return {mix(Color.r * Gain, 1.0f, Lift), mix(Color.g * Gain, 1.0f, Lift), mix(Color.b * Gain, 1.0f, Lift), Alpha};
}

inline float QmHudMediaIslandTargetHalfPanelExtra(float TargetPanelMinWidth, float PlannedUnifiedWidth)
{
	return 0.5f * std::max(0.0f, TargetPanelMinWidth - PlannedUnifiedWidth);
}

inline float QmHudMediaIslandAnimatedStatusGap(float BaseGap, float StatusAlpha, bool HasAnchor)
{
	return HasAnchor ? BaseGap * std::clamp(StatusAlpha, 0.0f, 1.0f) : 0.0f;
}

inline float QmHudMediaIslandLiquidSmoothStep(float Value)
{
	Value = std::clamp(Value, 0.0f, 1.0f);
	return Value * Value * (3.0f - 2.0f * Value);
}

inline float QmHudMediaIslandWaveBarHeight(int BarIndex, float TimeSeconds, float Activity)
{
	constexpr float RestHeight = 0.20f;
	Activity = std::clamp(Activity, 0.0f, 1.0f);
	if(Activity <= 0.0f)
		return RestHeight;

	const size_t Index = static_cast<size_t>(std::max(0, BarIndex)) % 7;
	constexpr std::array<float, 7> aPrimary = {2.718f, 4.571f, 6.433f, 3.639f, 5.509f, 7.447f, 8.527f};
	constexpr std::array<float, 7> aSecondary = {9.373f, 12.413f, 15.291f, 10.519f, 13.571f, 16.417f, 11.487f};
	const float Phase = static_cast<float>(Index) * 3.1f;
	const float Warp = 0.47f * std::sin(TimeSeconds * (0.43f + Index * 0.083f) + Phase);
	const float Primary = std::sin(TimeSeconds * aPrimary[Index] + Phase + Warp);
	const float Secondary = std::sin(TimeSeconds * aSecondary[Index] - Phase - Warp);
	const float Accent = std::sin(TimeSeconds * (17.113f + Index * 0.947f) + Phase);
	const float Pulse = 0.5f + 0.30f * Primary + 0.14f * Secondary + 0.06f * Accent;
	const float Envelope = 0.83f + 0.17f * std::sin(TimeSeconds * (0.317f + Index * 0.097f) - Phase);
	const float DynamicHeight = RestHeight + (1.0f - RestHeight) * QmHudMediaIslandLiquidSmoothStep(Pulse) * Envelope;
	return RestHeight + (DynamicHeight - RestHeight) * Activity;
}

inline float QmHudMediaIslandWaveBarSettleProgress(int BarIndex, int BarCount, float ElapsedSeconds)
{
	constexpr float LayerStaggerSeconds = 0.15f;
	constexpr float LayerSettleSeconds = 0.45f;
	if(BarCount <= 0)
		return 1.0f;

	BarIndex = std::clamp(BarIndex, 0, BarCount - 1);
	const int Layer = std::min(BarIndex, BarCount - 1 - BarIndex);
	const float LinearProgress = std::clamp((ElapsedSeconds - Layer * LayerStaggerSeconds) / LayerSettleSeconds, 0.0f, 1.0f);
	return LinearProgress * LinearProgress * (3.0f - 2.0f * LinearProgress);
}

struct SHudMediaIslandBlobPose
{
	float m_Travel = 0.0f;
	// 真实弹簧速度（单位：行程/秒）。形变通道直接取用，不再另设近似曲线。
	float m_Velocity = 0.0f;
	float m_RadiusScale = 0.0f;
	float m_StretchX = 1.0f;
	float m_StretchY = 1.0f;
	float m_ContentAlpha = 0.0f;
};

struct SHudMediaIslandLiquidCapsule
{
	CUIRect m_Rect{};
	float m_Radius = 0.0f;
	float m_SmoothUnion = 0.0f;
	float m_ContentAlpha = 0.0f;
};

struct SHudMediaIslandEntrancePose
{
	CUIRect m_Rect{};
	ColorRGBA m_BackgroundColor{};
	float m_Radius = 0.0f;
	float m_DisabledCornerRadius = 0.0f;
	float m_ContentAlpha = 0.0f;
};

inline float QmHudMediaIslandLiquidSegment(float Progress, float Start, float End)
{
	if(End <= Start)
		return Progress >= End ? 1.0f : 0.0f;
	return QmHudMediaIslandLiquidSmoothStep((Progress - Start) / (End - Start));
}

inline SHudMediaIslandEntrancePose QmHudMediaIslandEntrancePose(const CUIRect &TargetRect, float TargetRadius, const ColorRGBA &TargetColor, float Progress, float DropProgress = 1.0f, float ScreenTop = 0.0f)
{
	constexpr float InitialDiameter = QmHudMediaIslandScaled(16.0f);
	constexpr float InitialRadius = InitialDiameter * 0.5f;
	constexpr float InitialHiddenGap = QmHudMediaIslandScaled(2.0f);
	Progress = std::clamp(Progress, 0.0f, 1.0f);
	const float ShapeProgress = QmHudMediaIslandLiquidSmoothStep(Progress);
	const auto Lerp = [](float From, float To, float Amount) {
		return From + (To - From) * Amount;
	};

	const float TargetCenterX = TargetRect.x + TargetRect.w * 0.5f;
	const float TargetCenterY = TargetRect.y + TargetRect.h * 0.5f;
	const float Width = Lerp(InitialDiameter, TargetRect.w, ShapeProgress);
	const float Height = Lerp(InitialDiameter, TargetRect.h, ShapeProgress);
	DropProgress = std::clamp(DropProgress, 0.0f, 1.0f);
	const float DropEase = 1.0f - (1.0f - DropProgress) * (1.0f - DropProgress) * (1.0f - DropProgress);
	const float DropStartY = ScreenTop - InitialDiameter - InitialHiddenGap;
	const float DropEndY = TargetCenterY - InitialRadius;
	const float DropY = Lerp(DropStartY, DropEndY, DropEase);

	SHudMediaIslandEntrancePose Pose;
	Pose.m_Rect = {TargetCenterX - Width * 0.5f, TargetCenterY - Height * 0.5f, Width, Height};
	Pose.m_Rect.y += (DropY - DropEndY) * (1.0f - ShapeProgress);
	Pose.m_Radius = Lerp(InitialRadius, TargetRadius, ShapeProgress);
	Pose.m_DisabledCornerRadius = Lerp(InitialRadius, 0.0f, ShapeProgress);
	Pose.m_BackgroundColor = ColorRGBA(
		Lerp(0.0f, TargetColor.r, ShapeProgress),
		Lerp(0.0f, TargetColor.g, ShapeProgress),
		Lerp(0.0f, TargetColor.b, ShapeProgress),
		Lerp(1.0f, TargetColor.a, ShapeProgress));
	Pose.m_ContentAlpha = QmHudMediaIslandLiquidSegment(Progress, 0.92f, 1.0f);
	return Pose;
}

// ==== 入场弹簧驱动（可中断 + 速度继承） ====
// 掉落→展开两阶段各自独立弹簧轨道；展开阶段仅在掉落阶段完成后才开始（阶段语义保留）。
// 可见时目标为 1，隐藏时目标为 0：隐藏即打断，弹簧以当前速度回落，重现时继承速度继续。
// motion level 由 RequestAnimation 的 ApplyMotionLevel 统一处理（level 0 瞬移到位）。

// 掉落：临界阻尼，响应≈0.18s（落定不反弹）。
inline SUiSpringConfig QmHudMediaIslandEntranceDropSpring()
{
	SUiSpringConfig Spring;
	Spring.m_Mass = 1.0f;
	Spring.m_Stiffness = 1218.0f;
	Spring.m_Damping = 69.8f;
	Spring.m_RestEpsilon = 0.001f;
	Spring.m_RestVelocity = 0.02f;
	return Spring;
}

// 展开：轻微欠阻尼，响应≈0.66s（形态展开带一丝韧性）。
inline SUiSpringConfig QmHudMediaIslandEntranceExpandSpring()
{
	SUiSpringConfig Spring;
	Spring.m_Mass = 1.0f;
	Spring.m_Stiffness = 90.0f;
	Spring.m_Damping = 16.0f;
	Spring.m_RestEpsilon = 0.001f;
	Spring.m_RestVelocity = 0.02f;
	return Spring;
}

struct SHudMediaIslandEntranceSpringResult
{
	float m_DropProgress = 0.0f;
	float m_ExpandProgress = 0.0f;
};

inline SHudMediaIslandEntranceSpringResult QmHudMediaIslandResolveEntranceSprings(
	CUiV2AnimationRuntime &AnimRuntime,
	uint64_t DropNode,
	uint64_t ExpandNode,
	bool Visible,
	float DropSettledEpsilon = 0.001f)
{
	SHudMediaIslandEntranceSpringResult Result;
	// 首次出现时显式从隐藏态起步：引擎语义「无值=已同步到目标」，
	// 入场动画必须由调用方预置起点（与弹窗 ALPHA 预置同模式）。
	if(!AnimRuntime.HasValue(DropNode, EUiAnimProperty::ALPHA))
		AnimRuntime.SetValue(DropNode, EUiAnimProperty::ALPHA, 0.0f);
	const float DropTarget = Visible ? 1.0f : 0.0f;
	Result.m_DropProgress = ResolveUiPresentationStateValue(AnimRuntime, DropNode, EUiAnimProperty::ALPHA, DropTarget, QmHudMediaIslandEntranceDropSpring(), 3, DropSettledEpsilon);
	const float ExpandTarget = Visible && Result.m_DropProgress >= 1.0f - DropSettledEpsilon ? 1.0f : 0.0f;
	Result.m_ExpandProgress = ResolveUiPresentationStateValue(AnimRuntime, ExpandNode, EUiAnimProperty::ALPHA, ExpandTarget, QmHudMediaIslandEntranceExpandSpring(), 3, DropSettledEpsilon);
	return Result;
}

// 胶囊挤压形态：morph 弹簧进度驱动挤压量（SqueezeAmount=1 完全挤压，0 无挤压），
// 输出挤压后的目标矩形，供胶囊弹簧追赶。
inline void QmHudMediaIslandApplyCapsuleSqueeze(
	float FromCenterX, float FromWidth, float FromHeight, float SqueezeAmount,
	float BaseIslandHeight, float PaddingX, float ScreenPadding, float ScreenWidth,
	float &EffectiveX, float &EffectiveWidth, float &EffectiveHeight)
{
	const float WidthSqueeze = std::clamp(FromWidth * 0.08f, QmHudMediaIslandScaled(2.0f), QmHudMediaIslandScaled(7.0f)) * SqueezeAmount;
	const float HeightSqueeze = std::clamp(FromHeight * 0.10f, QmHudMediaIslandScaled(1.0f), QmHudMediaIslandScaled(2.4f)) * SqueezeAmount;
	EffectiveWidth = std::max(PaddingX * 2.0f + QmHudMediaIslandScaled(4.0f), FromWidth - WidthSqueeze);
	EffectiveHeight = std::max(BaseIslandHeight - QmHudMediaIslandScaled(2.0f), FromHeight - HeightSqueeze);
	EffectiveX = std::clamp(FromCenterX - EffectiveWidth * 0.5f, ScreenPadding, std::max(ScreenPadding, ScreenWidth - ScreenPadding - EffectiveWidth));
}

// ==== 副岛分离：解析欠阻尼弹簧 ====
// 驱动器不再是"进度线性累加 + 手工过冲曲线"，而是一个二阶欠阻尼系统。
// 这样"脱离瞬间冲过头、再被拉回"是弹簧动力学自然涌现的结果，而不是往缓动曲线上
// 叠一个正弦鼓包：旧做法峰值只有 +1.20%（约 0.15px）且发生在 p≈0.90，既看不见、
// 也不带速度，反向时还会产生速度突变（折角）。
//
// 取值依据：wn=9.0、zeta=0.60 给出 +9.48% 过冲、峰值在 0.436s —— 与旧曲线原本的
// 0.44s 响应窗口对齐（旧曲线在 0.44s 走完约 82%），所以"冲过头"发生在原有节奏里，
// 而不是把动画整体拖慢。按副岛约 12.4px 的分离行程换算，过冲约 1.2px，肉眼可见。
// wn 与 zeta 保持独立可调（两者共同决定过冲量与时刻）。
constexpr float QmHudMediaIslandBlobSpringDamping = 0.60f;
constexpr float QmHudMediaIslandBlobSpringAngularFrequency = 9.0f;
// 窗口取 12/wn ≈ 1.333s，使末端确实收敛（残差 |x-1| ≈ 8.3e-4、|v| ≈ 1.5e-3）。
// 过冲峰值仍在 0.436s，即原有节奏之内。
constexpr float QmHudMediaIslandBlobSpringWindowPeriods = 12.0f;
// 进入/退出共用同一对 (zeta, wn) 与同一窗口，只是方向相反。
// 退出不再额外加速：窗口内弹簧自然收敛到 0，加速会带走"被拉回"的过程本身。
// 速度归一化基准：wn=9.0、zeta=0.60 时速度峰值 4.49，取 4.6 使最大拉伸落在 1.065 附近。
constexpr float QmHudMediaIslandBlobSpringPeakVelocity = 4.6f;
// 停车判据：窗口走完 + 速度归零 + 离目标亚像素。阈值 0.002 对应约 12.4px 行程上的
// 0.025px，停车本身看不出来。
constexpr float QmHudMediaIslandBlobRestOffset = 0.002f;
constexpr float QmHudMediaIslandBlobRestVelocity = 0.002f;

struct SHudMediaIslandBlobSpring
{
	// 状态：位移与速度，始终朝"目标"（分离 1、收回 0）收敛。
	// 目标是常数，所以两个方向共用同一个二阶欠阻尼方程，切换目标不需要任何换算，
	// 位置与速度天然连续——这就是"带着分离时的速度被拉回"的来源。
	bool m_Initialized = false;
	bool m_TargetVisible = false;
	float m_Value = 0.0f;
	float m_Velocity = 0.0f;
	float m_StopSeconds = 0.0f;
	// 最近一次求值得到的显示进度（0..1，过冲按 1 处理）。供"是否需要渲染"之类的
	// 布尔判断复用，不参与动力学。
	mutable float m_Progress = 0.0f;
};

// 目标值：分离朝 1，收回朝 0。
inline float QmHudMediaIslandBlobSpringTarget(bool TargetVisible)
{
	return TargetVisible ? 1.0f : 0.0f;
}

inline float QmHudMediaIslandBlobSpringWindowSeconds()
{
	return QmHudMediaIslandBlobSpringAngularFrequency > 0.0f ? QmHudMediaIslandBlobSpringWindowPeriods / QmHudMediaIslandBlobSpringAngularFrequency : 0.0f;
}

// 直接求欠阻尼弹簧在真实帧间隔后的位移和速度，避免固定子步产生重复姿态。
inline void QmHudMediaIslandBlobSpringIntegrate(SHudMediaIslandBlobSpring &Spring, float Target, float StepSeconds)
{
	const double AngularFrequency = QmHudMediaIslandBlobSpringAngularFrequency;
	const double Damping = QmHudMediaIslandBlobSpringDamping;
	const double DecayRate = Damping * AngularFrequency;
	const double DampedFrequency = AngularFrequency * std::sqrt(1.0 - Damping * Damping);
	const double Displacement = static_cast<double>(Spring.m_Value) - Target;
	const double Velocity = Spring.m_Velocity;
	const double Phase = DampedFrequency * StepSeconds;
	const double Decay = std::exp(-DecayRate * StepSeconds);
	const double CosPhase = std::cos(Phase);
	const double SinPhase = std::sin(Phase);
	Spring.m_Value = static_cast<float>(Target + Decay * (Displacement * CosPhase + (Velocity + DecayRate * Displacement) / DampedFrequency * SinPhase));
	Spring.m_Velocity = static_cast<float>(Decay * (Velocity * CosPhase - (DecayRate * Velocity + AngularFrequency * AngularFrequency * Displacement) / DampedFrequency * SinPhase));
}

// 按完整经过时间推进，任意刷新率和分帧方式都沿同一条连续轨迹运动。
inline void QmHudMediaIslandBlobSpringAdvance(SHudMediaIslandBlobSpring &Spring, float DeltaSeconds, float PeriodSeconds, bool TargetVisible)
{
	if(!Spring.m_Initialized)
	{
		Spring.m_Initialized = true;
		Spring.m_TargetVisible = TargetVisible;
		// 分离从 0 起步（尚未出现）；收回从 1 起步（已分离）。
		Spring.m_Value = TargetVisible ? 0.0f : 1.0f;
		Spring.m_Velocity = 0.0f;
		Spring.m_StopSeconds = 0.0f;
		Spring.m_Progress = Spring.m_Value;
	}
	const float Target = QmHudMediaIslandBlobSpringTarget(TargetVisible);
	// 目标翻转：状态原样继续，只是开始朝新目标收敛，并且窗口重新计时。
	// 位置与速度因此在反转瞬间完全连续——旧实现（线性进度反向）正是在这里突变，
	// 看起来像被"急刹车"。
	if(TargetVisible != Spring.m_TargetVisible)
	{
		Spring.m_TargetVisible = TargetVisible;
		Spring.m_StopSeconds = 0.0f;
	}
	if(DeltaSeconds > 0.0f)
	{
		const float Period = std::max(0.0f, PeriodSeconds);
		// 把"已消耗的子步时间"累加后再取整，未满一个子步的余量留在累加器里。
		// 关键是累加器只保存余量（< 一个子步），所以同一总时长无论被切成多少帧，
		// 走过的子步序列都一样 —— 帧率不影响结果。
		// 静止状态无需重复求解；长帧也只求解一次，不截断时间或积压追帧。
		if(Spring.m_Value != Target || Spring.m_Velocity != 0.0f)
			QmHudMediaIslandBlobSpringIntegrate(Spring, Target, DeltaSeconds);
		Spring.m_StopSeconds += DeltaSeconds;
		// 窗口走完、速度归零、且已贴住目标（亚像素）时停车，
		// 让静止位姿精确落在 1 / 0（指数尾巴在数学上永远到不了零）。
		// 判据必须看"离目标的距离"：过冲峰值处速度也为零，只看速度会停在峰值上。
		if(Spring.m_StopSeconds >= Period && std::abs(Spring.m_Velocity) <= QmHudMediaIslandBlobRestVelocity && std::abs(Spring.m_Value - Target) <= QmHudMediaIslandBlobRestOffset)
		{
			Spring.m_Value = Target;
			Spring.m_Velocity = 0.0f;
		}
	}
	Spring.m_Progress = std::clamp(Spring.m_Value, 0.0f, 1.0f);
}

// 降级（motion level 0）时直接落到目标位姿，不做插值。
inline void QmHudMediaIslandBlobSetBinary(SHudMediaIslandBlobSpring &Spring, bool TargetVisible)
{
	Spring.m_Initialized = true;
	Spring.m_TargetVisible = TargetVisible;
	Spring.m_Value = QmHudMediaIslandBlobSpringTarget(TargetVisible);
	Spring.m_Velocity = 0.0f;
	Spring.m_StopSeconds = QmHudMediaIslandBlobSpringWindowSeconds();
	Spring.m_Progress = Spring.m_Value;
}

// 显示用分离进度：0 = 仍与主岛相连/未出现，1 = 已完全分离（过冲阶段按 1 处理）。
// 进入方向下它就是位移本身。
inline float QmHudMediaIslandBlobProgressOf(float Travel)
{
	return std::clamp(Travel, 0.0f, 1.0f);
}

inline float QmHudMediaIslandBlobProgress(const SHudMediaIslandBlobSpring &Spring)
{
	// 由 Sample 维护的显示进度（已 clamp 到 0..1），不重新求值以免方向语义歧义。
	return QmHudMediaIslandBlobProgressOf(Spring.m_Progress);
}

inline SHudMediaIslandBlobPose QmHudMediaIslandBlobPose(const SHudMediaIslandBlobSpring &Spring)
{
	SHudMediaIslandBlobPose Pose = {};
	Pose.m_Travel = Spring.m_Value;
	Pose.m_Velocity = Spring.m_Velocity;
	// 分离方向的过冲要保留（这正是"冲过头再拉回"），但收回不允许越过生成点，
	// 否则副岛会反向飞出去。
	Pose.m_Travel = std::max(0.0f, Pose.m_Travel);
	Pose.m_RadiusScale = QmHudMediaIslandLiquidSmoothStep(std::clamp(Pose.m_Travel * 1.55f, 0.0f, 1.0f));
	const float Motion = std::clamp(std::abs(Pose.m_Velocity) / QmHudMediaIslandBlobSpringPeakVelocity, 0.0f, 1.0f);
	// 分离开始/结束时都保留一点横向拉伸，维持液滴被拉断的观感。
	const float SeparationProgress = std::clamp(Pose.m_Travel / 0.95f, 0.0f, 1.0f);
	const float SeparationStretch = std::sin(3.14159265f * SeparationProgress);
	Pose.m_StretchX = 1.0f + Motion * 0.065f + SeparationStretch * 0.018f;
	Pose.m_StretchY = 1.0f - Motion * 0.035f - SeparationStretch * 0.010f;
	Pose.m_ContentAlpha = QmHudMediaIslandLiquidSmoothStep(std::clamp((Pose.m_RadiusScale - 0.25f) / 0.75f, 0.0f, 1.0f));
	return Pose;
}

inline float QmHudMediaIslandBlobBlend(float Radius, float RadiusScale)
{
	return std::max(0.0f, Radius) * 0.72f * std::clamp(RadiusScale, 0.0f, 1.0f);
}

inline float QmHudMediaIslandBlobConnectionStrength(float Travel)
{
	constexpr float DetachStart = 0.86f;
	constexpr float DetachEnd = 0.985f;
	const float DetachProgress = std::clamp((Travel - DetachStart) / (DetachEnd - DetachStart), 0.0f, 1.0f);
	return 1.0f - QmHudMediaIslandLiquidSmoothStep(DetachProgress);
}

inline SHudMediaIslandLiquidCapsule QmHudMediaIslandRightBlobCapsule(float MainRight, float CenterY, float Radius, float ContentWidth, float RestGap, const SHudMediaIslandBlobPose &Pose)
{
	Radius = std::max(0.0f, Radius);
	const float Diameter = Radius * 2.0f;
	const float FinalWidth = std::max(Diameter, ContentWidth);
	const float SpawnCenterX = MainRight - Radius * 0.15f;
	const float FinalCenterX = MainRight + std::max(0.0f, RestGap) + FinalWidth * 0.5f;
	const auto Lerp = [](float From, float To, float Amount) {
		// 上界 1.0 之上留给分离过冲：弹簧峰值约 1.095（zeta=0.60），
		// 旧的 1.1 上限刚好够用，保留它以免未来调参时被静默削平。
		return From + (To - From) * std::clamp(Amount, 0.0f, 1.12f);
	};
	const float CenterX = Lerp(SpawnCenterX, FinalCenterX, Pose.m_Travel);
	// 内容宽度/半径不参与过冲，避免文字被拉伸。
	const float BaseWidth = Lerp(Diameter, FinalWidth, std::clamp(Pose.m_ContentAlpha, 0.0f, 1.0f));
	const float Width = std::max(0.0f, BaseWidth * Pose.m_RadiusScale * Pose.m_StretchX);
	const float Height = std::max(0.0f, Diameter * Pose.m_RadiusScale * Pose.m_StretchY);

	SHudMediaIslandLiquidCapsule Capsule;
	Capsule.m_Rect = {CenterX - Width * 0.5f, CenterY - Height * 0.5f, Width, Height};
	Capsule.m_Radius = std::min(Width, Height) * 0.5f;
	Capsule.m_SmoothUnion = QmHudMediaIslandBlobBlend(Radius, Pose.m_RadiusScale) * QmHudMediaIslandBlobConnectionStrength(Pose.m_Travel);
	Capsule.m_ContentAlpha = Pose.m_ContentAlpha;
	return Capsule;
}

// 每帧推进一步：同一 tick 内重复调用不会重复推进（卫星在同帧会被采样两次）。
inline void QmHudAdvanceMediaIslandLiquidProgress(SHudMediaIslandBlobSpring &Spring, int64_t &LastTick, int64_t Now, bool TargetVisible, bool MotionEnabled)
{
	if(LastTick == Now)
		return;
	const double RawDelta = LastTick > 0 && Now > LastTick ? (Now - LastTick) / (double)time_freq() : 0.0;
	LastTick = Now;
	if(!MotionEnabled)
	{
		QmHudMediaIslandBlobSetBinary(Spring, TargetVisible);
		return;
	}
	const float PeriodSeconds = QmHudMediaIslandBlobSpringWindowSeconds();
	const float DeltaSeconds = static_cast<float>(RawDelta);
	QmHudMediaIslandBlobSpringAdvance(Spring, DeltaSeconds, PeriodSeconds, TargetVisible);
}

constexpr float SpectatorSatellitePaddingX = QmHudMediaIslandScaled(3.6f);

struct SHudMediaIslandSpectatorContentLayout
{
	float m_CapsuleWidth;
	float m_IconVisualX;
	float m_CountVisualX;
};

inline SHudMediaIslandSpectatorContentLayout QmHudMediaIslandSpectatorContentLayout(float CapsuleX, float CapsuleWidth, float BaseHeight, float PaddingX, float IconVisualWidth, float Gap, float CountVisualWidth, float CountAlpha)
{
	const float GroupWidth = IconVisualWidth + Gap + CountVisualWidth;
	const float CenterX = CapsuleX + CapsuleWidth * 0.5f;
	const float GroupX = CenterX - GroupWidth * 0.5f;
	return {std::max(BaseHeight, GroupWidth + PaddingX * 2.0f),
		mix(CenterX - IconVisualWidth * 0.5f, GroupX, std::clamp(CountAlpha, 0.0f, 1.0f)),
		GroupX + IconVisualWidth + Gap};
}

struct SHudMediaIslandRightMetaLayout
{
	float m_WaveformSlotX;
	float m_TeamX;
	float m_TitleRight;
};

inline SHudMediaIslandRightMetaLayout QmHudMediaIslandRightMetaLayout(float IslandX, float IslandWidth, float PaddingX, float Gap, bool ShowWaveform, float WaveformSlotWidth, bool ShowTeam, float TeamWidth)
{
	const float Right = IslandX + IslandWidth - PaddingX;
	const float TeamX = Right - (ShowTeam ? TeamWidth : 0.0f);
	const float WaveX = TeamX - (ShowWaveform && ShowTeam ? Gap : 0.0f) - (ShowWaveform ? WaveformSlotWidth : 0.0f);
	return {WaveX, TeamX, WaveX - Gap};
}

struct SHudMediaIslandSpectatorIconPose
{
	float m_OpenAlpha = 0.0f;
	float m_ClosedAlpha = 1.0f;
	float m_OpenScaleX = 0.88f;
	float m_OpenScaleY = 0.44f;
	float m_ClosedScale = 1.0f;
	float m_CountAlpha = 0.0f;
	float m_CountOffsetX = -QmHudMediaIslandScaled(3.0f);
};

// 观战眼睛的睁眼动画**刻意**使用各向异性缩放（纵向压扁 0.44 → 1.0 展开），
// 因此显式豁免「图标等比绘制」契约：这是全工程唯一一处允许非等比缩放的图标动画。
// 静止态 X/Y 缩放均为 1.0，所以静止时仍按 1:1 绘制。
inline constexpr bool QM_HUD_SPECTATOR_EYE_PRESERVE_ASPECT = false;

inline float QmHudAdvanceMediaIslandSpectatorIconProgress(float Current, float DeltaSeconds, int MotionLevel)
{
	Current = std::clamp(Current, 0.0f, 1.0f);
	MotionLevel = std::clamp(MotionLevel, 0, 2);
	if(MotionLevel == 0)
		return 1.0f;
	if(DeltaSeconds <= 0.0f)
		return Current;
	const float DurationSeconds = 0.180f * (MotionLevel == 1 ? 0.45f : 1.0f);
	return std::clamp(Current + DeltaSeconds / DurationSeconds, 0.0f, 1.0f);
}

inline float QmHudMediaIslandSpectatorIconProgressDuringExit(float IconProgressAtStart, float LiquidProgressAtStart, float LiquidProgress)
{
	IconProgressAtStart = std::clamp(IconProgressAtStart, 0.0f, 1.0f);
	LiquidProgressAtStart = std::clamp(LiquidProgressAtStart, 0.0f, 1.0f);
	LiquidProgress = std::clamp(LiquidProgress, 0.0f, 1.0f);
	if(LiquidProgressAtStart <= 0.0f)
		return 0.0f;
	return IconProgressAtStart * std::clamp(LiquidProgress / LiquidProgressAtStart, 0.0f, 1.0f);
}

inline SHudMediaIslandSpectatorIconPose QmHudMediaIslandSpectatorIconPose(float Progress)
{
	const float Eased = QmHudMediaIslandLiquidSmoothStep(Progress);
	SHudMediaIslandSpectatorIconPose Pose;
	Pose.m_OpenAlpha = Eased;
	Pose.m_ClosedAlpha = 1.0f - Eased;
	Pose.m_OpenScaleX = 0.88f + 0.12f * Eased;
	Pose.m_OpenScaleY = 0.44f + 0.56f * Eased;
	Pose.m_ClosedScale = 1.0f - 0.12f * Eased;
	Pose.m_CountAlpha = Eased;
	Pose.m_CountOffsetX = -QmHudMediaIslandScaled(3.0f) * (1.0f - Eased);
	return Pose;
}

inline bool QmHudMediaIslandShouldAnimateSpectatorEyeOpen(bool HasSpectators, bool HadSpectators, float LiquidProgress)
{
	return HasSpectators && !HadSpectators && LiquidProgress > 0.0f;
}

inline float QmHudMediaIslandSpectatorCountAlpha(bool HasSpectators, const SHudMediaIslandSpectatorIconPose &Pose)
{
	return HasSpectators ? Pose.m_CountAlpha : 0.0f;
}

// Value-only inputs for the GPU media-island SDF command. The renderer owns
// the fixed ABI packing; HUD animation state stays independent of backend
// handles and command-buffer lifetime.
constexpr int QmHudMediaIslandSdfMaxItems = IGraphics::MEDIA_ISLAND_SDF_MAX_ITEMS;

struct SHudMediaIslandSdfItem
{
	vec2 m_Center{};
	vec2 m_Radii{};
	float m_SmoothUnion = 0.0f;
	float m_ContentAlpha = 0.0f;
	float m_ContentScale = 1.0f;
	float m_CountdownProgress = 0.0f;
	ColorRGBA m_RingColor{};
};

inline SHudMediaIslandSdfItem QmHudMediaIslandLeftBlobItem(float MainLeft, float CenterY, float Radius, float FinalCenterX, float FinalWidth, const SHudMediaIslandBlobPose &Pose, bool KeepOutsideMain)
{
	const float SpawnCenterX = MainLeft + Radius * 0.15f;
	const float BlobWidth = mix(Radius * 2.0f, FinalWidth, Pose.m_ContentAlpha);
	SHudMediaIslandSdfItem Item;
	Item.m_Radii = vec2(
		BlobWidth * 0.5f * Pose.m_RadiusScale * Pose.m_StretchX,
		Radius * Pose.m_RadiusScale * Pose.m_StretchY);
	float CenterX = mix(SpawnCenterX, FinalCenterX, Pose.m_Travel);
	// 没有左侧内容承接液滴时，伸出和收回都沿外边缘进行，避免遮住计时器。
	if(KeepOutsideMain)
		CenterX = std::min(CenterX, MainLeft - Item.m_Radii.x);
	Item.m_Center = vec2(CenterX, CenterY);
	Item.m_SmoothUnion = QmHudMediaIslandBlobBlend(Radius, Pose.m_RadiusScale) * QmHudMediaIslandBlobConnectionStrength(Pose.m_Travel);
	Item.m_ContentAlpha = Pose.m_ContentAlpha;
	Item.m_ContentScale = std::clamp(Pose.m_RadiusScale, 0.0f, 1.0f);
	return Item;
}

struct SHudMediaIslandSdfCapsule
{
	CUIRect m_Rect{};
	float m_Radius = 0.0f;
	float m_SmoothUnion = 0.0f;
};

// 背景色不透明度低于 100% 时准备模糊底图，0% 时保留纯模糊。
// 着色器独立合成模糊底图，Background.a 只控制背景染色。
inline bool QmHudMediaIslandShouldPrepareBackdropBlur(int BackgroundOpacity, bool GaussianBlurEnabled)
{
	return GaussianBlurEnabled && BackgroundOpacity < 100;
}

inline vec4 QmHudMediaIslandBackdropUv(const CUIRect &OuterRect, const CUIRect &ScreenRect)
{
	if(OuterRect.w <= 0.0f || OuterRect.h <= 0.0f || ScreenRect.w <= 0.0f || ScreenRect.h <= 0.0f)
		return vec4();
	return vec4(
		(OuterRect.x - ScreenRect.x) / ScreenRect.w,
		1.0f - (OuterRect.y - ScreenRect.y) / ScreenRect.h,
		OuterRect.w / ScreenRect.w,
		-OuterRect.h / ScreenRect.h);
}

struct SHudMediaIslandSdfRenderState
{
	CUIRect m_Rect{};
	CUIRect m_MainRect{};
	float m_MainRadius = 0.0f;
	int m_MainCorners = IGraphics::CORNER_NONE;
	float m_MainDisabledCornerRadius = 0.0f;
	float m_ShellRippleAmplitude = 0.0f;
	float m_ShellRipplePhase = 0.0f;
	std::array<SHudMediaIslandSdfItem, QmHudMediaIslandSdfMaxItems> m_Items{};
	int m_ItemCount = 0;
	bool m_HasRightCapsule = false;
	SHudMediaIslandSdfCapsule m_RightCapsule{};
	SHudMediaIslandSdfCapsule m_AttachedCard{};
	SHudIslandGlow m_Glow{};
	float m_RingRadius = 0.0f;
	float m_RingThickness = 0.0f;
	ColorRGBA m_BackgroundColor{};
	float m_ScreenPixelSize = 1.0f;
	float m_OuterShadowSize = 0.0f;
	float m_OuterShadowOpacity = 0.0f;
	// 轮廓环：贴着主体外轮廓（圆角矩形/胶囊）绕一圈的倒计时环，供「一整块宽岛」使用。
	// 厚度为 0 时关闭，退回「每个 item 各自一个圆环」的卫星环语义（HUD 动态岛走那条）。
	float m_OutlineRingThickness = 0.0f;
	// 环中心线相对主体轮廓外扩的距离；环整条都在轮廓外侧。
	float m_OutlineRingOffset = 0.0f;
	vec4 m_BackdropUv{};
};

inline float QmHudMediaIslandSdfPadding(const SHudMediaIslandSdfRenderState &State)
{
	float MaxSmoothUnion = State.m_AttachedCard.m_SmoothUnion;
	const int ItemCount = std::clamp(State.m_ItemCount, 0, QmHudMediaIslandSdfMaxItems);
	for(int i = 0; i < ItemCount; ++i)
		MaxSmoothUnion = std::max(MaxSmoothUnion, State.m_Items[i].m_SmoothUnion);
	if(ItemCount > 1)
		MaxSmoothUnion = std::max(MaxSmoothUnion, std::max(0.0f, State.m_MainRadius) * 0.28f);
	if(State.m_HasRightCapsule)
		MaxSmoothUnion = std::max(MaxSmoothUnion, State.m_RightCapsule.m_SmoothUnion);

	// SmoothUnion can move the zero contour outwards by Blend / 4. Keep the
	// shader feather inside the quad as well, otherwise the liquid edge clips.
	const float Feather = std::max(State.m_ScreenPixelSize, 0.0001f) * 0.9f;
	const float GlowReach = std::max(ui_token::island_glow::HALO_PIXELS, State.m_Glow.m_RimPixels * 0.5f);
	const float Halo = State.m_Glow.m_Alpha > 0.0f ? GlowReach * State.m_ScreenPixelSize : 0.0f;
	const float ShapeOverflow = std::max(0.0f, MaxSmoothUnion) * 0.25f + Feather + Halo;
	const float ShadowOverflow = std::max(0.0f, State.m_OuterShadowSize) + Feather;
	// 轮廓环整条都在主体外侧：外沿 = 中心线外扩距离 + 半个厚度。
	const float OutlineOverflow = std::max(0.0f, State.m_OutlineRingOffset) + std::max(0.0f, State.m_OutlineRingThickness) * 0.5f + Feather;
	// 形变后的阴影与融合轮廓也需要保留涟漪的外扩空间。
	return std::max(1.5f, std::max(std::max(ShapeOverflow, ShadowOverflow), OutlineOverflow)) + std::max(0.0f, State.m_ShellRippleAmplitude);
}

inline CUIRect QmHudMediaIslandSdfOuterRect(const SHudMediaIslandSdfRenderState &State)
{
	float Left = State.m_MainRect.x;
	float Top = State.m_MainRect.y;
	float Right = State.m_MainRect.x + State.m_MainRect.w;
	float Bottom = State.m_MainRect.y + State.m_MainRect.h;
	const int ItemCount = std::clamp(State.m_ItemCount, 0, QmHudMediaIslandSdfMaxItems);
	for(int i = 0; i < ItemCount; ++i)
	{
		const SHudMediaIslandSdfItem &Item = State.m_Items[i];
		const float RadiusX = std::max(0.0f, Item.m_Radii.x);
		const float RadiusY = std::max(0.0f, Item.m_Radii.y);
		Left = std::min(Left, Item.m_Center.x - RadiusX);
		Top = std::min(Top, Item.m_Center.y - RadiusY);
		Right = std::max(Right, Item.m_Center.x + RadiusX);
		Bottom = std::max(Bottom, Item.m_Center.y + RadiusY);
	}
	for(const auto *pCapsule : {State.m_HasRightCapsule ? &State.m_RightCapsule : nullptr, &State.m_AttachedCard})
	{
		if(!pCapsule || pCapsule->m_Rect.w <= 0.0f || pCapsule->m_Rect.h <= 0.0f)
			continue;
		const CUIRect &Rect = pCapsule->m_Rect;
		Left = std::min(Left, Rect.x);
		Top = std::min(Top, Rect.y);
		Right = std::max(Right, Rect.x + Rect.w);
		Bottom = std::max(Bottom, Rect.y + Rect.h);
	}

	const float Padding = QmHudMediaIslandSdfPadding(State);
	return {Left - Padding, Top - Padding, Right - Left + Padding * 2.0f, Bottom - Top + Padding * 2.0f};
}

inline vec4 QmHudMediaIslandSdfRectVec4(const CUIRect &Rect)
{
	return vec4(Rect.x, Rect.y, Rect.w, Rect.h);
}

inline SHudMediaIslandSdfRenderState QmHudRecordingDotSdfState(vec2 Center, float DotSize, float Alpha, float ScreenPixelSize)
{
	const float Radius = DotSize * 0.5f;
	SHudMediaIslandSdfRenderState State;
	State.m_MainRect = {Center.x - Radius, Center.y - Radius, DotSize, DotSize};
	State.m_MainRadius = Radius;
	State.m_MainCorners = IGraphics::CORNER_ALL;
	State.m_BackgroundColor = ColorRGBA(1.0f, 0.15f, 0.15f, Alpha);
	State.m_ScreenPixelSize = std::max(ScreenPixelSize, 0.0001f);
	State.m_Rect = QmHudMediaIslandSdfOuterRect(State);
	return State;
}

inline bool QmHudMediaIslandBuildGpuSdfParams(const SHudMediaIslandSdfRenderState &State, IGraphics::SMediaIslandSdfParams &Params)
{
	if(State.m_Rect.w <= 0.0f || State.m_Rect.h <= 0.0f || State.m_MainRect.w <= 0.0f || State.m_MainRect.h <= 0.0f || State.m_ItemCount < 0 || State.m_ItemCount > QmHudMediaIslandSdfMaxItems)
		return false;

	Params.Clear();
	Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_CARD_RECT] = QmHudMediaIslandSdfRectVec4(State.m_AttachedCard.m_Rect);
	// z 复用为流光描边不透明度，保持命令缓冲布局不变。
	Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_CARD_PARAMS] = vec4(State.m_AttachedCard.m_Radius, State.m_AttachedCard.m_SmoothUnion, State.m_Glow.m_RimOpacity, 0);
	Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_RECT] = QmHudMediaIslandSdfRectVec4(State.m_Rect);
	Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_MAIN_RECT] = QmHudMediaIslandSdfRectVec4(State.m_MainRect);
	Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_CAPSULE_RECT] = QmHudMediaIslandSdfRectVec4(State.m_RightCapsule.m_Rect);
	Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_BACKGROUND] = vec4(State.m_BackgroundColor.r, State.m_BackgroundColor.g, State.m_BackgroundColor.b, State.m_BackgroundColor.a);
	Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_MAIN_PARAMS] = vec4(State.m_MainRadius, State.m_MainDisabledCornerRadius, State.m_RingRadius, State.m_RingThickness);
	Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_METADATA] = vec4((float)State.m_ItemCount, (float)State.m_MainCorners, State.m_HasRightCapsule ? 1.0f : 0.0f, std::max(State.m_ScreenPixelSize, 0.0001f));
	// 复用原先空闲的 z/w 分量，保持命令缓冲和两种着色器的布局不变。
	Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_CAPSULE_PARAMS] = vec4(State.m_RightCapsule.m_Radius, State.m_RightCapsule.m_SmoothUnion, std::max(0.0f, State.m_ShellRippleAmplitude), State.m_ShellRipplePhase);
	Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_RESERVED] = vec4(std::max(0.0f, State.m_OuterShadowSize), std::clamp(State.m_OuterShadowOpacity, 0.0f, 1.0f), std::max(0.0f, State.m_OutlineRingThickness), std::max(0.0f, State.m_OutlineRingOffset));
	Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_BACKDROP_UV] = State.m_BackdropUv;
	if(State.m_Glow.m_Alpha > 0.0f)
	{
		using TParams = IGraphics::SMediaIslandSdfParams;
		const float Pixel = std::max(State.m_ScreenPixelSize, 0.0001f);
		// 与几何回退路径同口径：描边半宽不超过主体短边的 45%，避免小岛/附卡被整块清底。
		const float MaxRim = std::min(State.m_MainRect.w, State.m_MainRect.h) * 0.45f;
		const float Rim = std::min(State.m_Glow.m_RimPixels * Pixel, MaxRim);
		Params.m_aData[TParams::DATA_GLOW] = vec4(State.m_Glow.m_Phase, State.m_Glow.m_Alpha,
			Rim, ui_token::island_glow::HALO_PIXELS * Pixel);
		for(size_t i = 0; i < State.m_Glow.m_aColors.size(); ++i)
		{
			const ColorRGBA &Color = State.m_Glow.m_aColors[i];
			Params.m_aData[TParams::DATA_GLOW_COLORS + i] = vec4(Color.r, Color.g, Color.b, Color.a);
		}
	}

	for(int i = 0; i < State.m_ItemCount; ++i)
	{
		const SHudMediaIslandSdfItem &Item = State.m_Items[i];
		Params.Item(i, 0) = vec4(Item.m_Center.x, Item.m_Center.y, Item.m_Radii.x, Item.m_Radii.y);
		Params.Item(i, 1) = vec4(Item.m_SmoothUnion, Item.m_ContentAlpha, Item.m_ContentScale, std::clamp(Item.m_CountdownProgress, 0.0f, 1.0f));
		Params.Item(i, 2) = vec4(Item.m_RingColor.r, Item.m_RingColor.g, Item.m_RingColor.b, Item.m_RingColor.a);
	}
	Params.SetItemCount(State.m_ItemCount);
	Params.SetMainCorners(State.m_MainCorners);
	Params.SetHasRightCapsule(State.m_HasRightCapsule);
	return true;
}

inline float QmHudMediaIslandSdfCircle(vec2 Point, vec2 Center, float Radius)
{
	return distance(Point, Center) - std::max(0.0f, Radius);
}

inline float QmHudMediaIslandSdfRoundedRect(vec2 Point, const CUIRect &Rect, float Radius, int Corners, float DisabledCornerRadius = 0.0f)
{
	if(Rect.w <= 0.0f || Rect.h <= 0.0f)
		return 1000000.0f;

	const vec2 HalfSize(Rect.w * 0.5f, Rect.h * 0.5f);
	const vec2 Center(Rect.x + HalfSize.x, Rect.y + HalfSize.y);
	const vec2 Local = Point - Center;
	int Corner = IGraphics::CORNER_BR;
	if(Local.x < 0.0f)
		Corner = Local.y < 0.0f ? IGraphics::CORNER_TL : IGraphics::CORNER_BL;
	else if(Local.y < 0.0f)
		Corner = IGraphics::CORNER_TR;

	const float RequestedCornerRadius = (Corners & Corner) != 0 ? Radius : DisabledCornerRadius;
	const float CornerRadius = std::clamp(RequestedCornerRadius, 0.0f, std::min(HalfSize.x, HalfSize.y));
	const vec2 DistanceToInner(
		std::abs(Local.x) - HalfSize.x + CornerRadius,
		std::abs(Local.y) - HalfSize.y + CornerRadius);
	const vec2 Outside(std::max(DistanceToInner.x, 0.0f), std::max(DistanceToInner.y, 0.0f));
	return length(Outside) + std::min(std::max(DistanceToInner.x, DistanceToInner.y), 0.0f) - CornerRadius;
}

inline float QmHudMediaIslandSdfSmoothUnion(float Left, float Right, float Blend)
{
	if(Blend <= 0.0f)
		return std::min(Left, Right);
	const float H = std::max(Blend - std::abs(Left - Right), 0.0f) / Blend;
	return std::min(Left, Right) - H * H * Blend * 0.25f;
}

inline void QmHudSortMediaIslandCountdowns(SHudMediaIslandCountdownInput *pInputs, size_t Count)
{
	if(pInputs == nullptr || Count < 2)
		return;

	std::stable_sort(pInputs, pInputs + Count, [](const SHudMediaIslandCountdownInput &Left, const SHudMediaIslandCountdownInput &Right) {
		if(Left.m_Type != Right.m_Type)
			return static_cast<int>(Left.m_Type) < static_cast<int>(Right.m_Type);
		if(Left.m_TriggerTick != Right.m_TriggerTick)
			return Left.m_TriggerTick < Right.m_TriggerTick;
		return Left.m_Id < Right.m_Id;
	});
}

inline float QmHudMediaIslandCountdownProgress(const SHudMediaIslandCountdownInput &Input, int64_t Now)
{
	if(Input.m_DurationTicks <= 0)
		return 0.0f;
	return std::clamp((Input.m_EndTick - Now) / static_cast<float>(Input.m_DurationTicks), 0.0f, 1.0f);
}

inline float QmHudMediaIslandDesiredBottomWidth(
	bool ShowLyrics,
	bool ShowTopRow,
	bool HasUtilityContent,
	float UtilityContentWidth,
	float LyricsOnlyContentWidth,
	float MaxUnifiedWidth,
	float HorizontalPadding)
{
	if(!HasUtilityContent && !ShowLyrics)
		return 0.0f;

	const float ClampedMaxWidth = std::max(0.0f, MaxUnifiedWidth);
	const float ClampedPadding = std::max(0.0f, HorizontalPadding);
	const float MaxContentWidth = std::max(0.0f, ClampedMaxWidth - ClampedPadding * 2.0f);
	float ContentWidth = HasUtilityContent ? std::max(0.0f, UtilityContentWidth) : 0.0f;
	if(ShowLyrics)
		ContentWidth = std::max(ContentWidth, std::max(0.0f, LyricsOnlyContentWidth));
	ContentWidth = std::min(ContentWidth, MaxContentWidth);
	return std::min(ClampedMaxWidth, ContentWidth + ClampedPadding * 2.0f);
}

inline float QmHudMediaIslandSatelliteWidth(int ItemCount, float Diameter, float ItemGap)
{
	if(ItemCount <= 0 || Diameter <= 0.0f)
		return 0.0f;
	return Diameter * ItemCount + std::max(0, ItemCount - 1) * std::max(0.0f, ItemGap);
}

inline int QmHudMediaIslandSwitchInstanceId(int Team, int Number)
{
	return (Team << 8) | (Number & 0xff);
}

template<size_t N>
inline int QmHudAppendMediaIslandSwitches(const SHudSwitchCountdownTracker &Tracker, int Team, int CurrentTick, std::array<SHudMediaIslandCountdownInput, N> &aInputs, int Count)
{
	if(Count < 0 || Count >= (int)N)
		return Count;

	SHudSwitchCountdownSelection Selection;
	for(const auto &Entry : Tracker.TeamEntries(Team))
		Selection.AddIsland(Team, Entry.m_Number, Entry.m_TouchTick, Entry.m_EndTick, CurrentTick);

	// 先选出最近三条，再按触发时间从早到晚填入交换请求剩余的位置。
	for(int i = Selection.m_Count - 1; i >= 0 && Count < (int)N; --i)
	{
		const auto &Entry = Selection.m_aEntries[i];
		auto &Input = aInputs[Count++];
		Input = {EHudMediaIslandCountdownType::SWITCH, QmHudMediaIslandSwitchInstanceId(Team, Entry.m_Number),
			Entry.m_TriggerTick, Entry.m_EndTick, Entry.m_EndTick - Entry.m_TriggerTick};
		Input.m_Progress = QmHudMediaIslandCountdownProgress(Input, CurrentTick);
	}
	return Count;
}

namespace HudMediaIslandDetail
{
	inline bool ParsePositiveSeconds(const char *pText, int &Seconds, const char **ppEnd)
	{
		if(pText == nullptr || pText[0] < '0' || pText[0] > '9')
			return false;

		int Value = 0;
		const char *pCursor = pText;
		while(*pCursor >= '0' && *pCursor <= '9')
		{
			if(Value > 31536000)
				return false;
			Value = Value * 10 + (*pCursor - '0');
			++pCursor;
		}
		if(Value <= 0)
			return false;

		Seconds = Value;
		if(ppEnd != nullptr)
			*ppEnd = pCursor;
		return true;
	}

	inline bool ParseSpamBroadcastForName(const char *pText, const char *pExpected, int &Seconds)
	{
		if(pText == nullptr || pText[0] != '\'' || pExpected == nullptr || pExpected[0] == '\0')
			return false;
		const int NameLength = str_length(pExpected);
		if(str_length(pText) <= NameLength + 1 || str_comp_num(pText + 1, pExpected, NameLength) != 0 || pText[NameLength + 1] != '\'')
			return false;

		// 服务端文案已中文化（'%s' 已被禁言 %d 秒（Spam protection）），两种语言都要认；
		// 禁言原因本身仍是英文常量 "Spam protection"，所以只有前后缀需要分语言。
		constexpr const char *pMutedPrefix = " has been muted for ";
		constexpr const char *pMutedPrefixZh = " 已被禁言 ";
		constexpr const char *pMutedSuffix = " seconds (Spam protection)";
		constexpr const char *pMutedSuffixZh = " 秒（Spam protection）";

		const char *pRest = pText + NameLength + 2;
		const char *pSeconds = str_startswith(pRest, pMutedPrefix);
		const char *pSuffix = pMutedSuffix;
		if(pSeconds == nullptr)
		{
			pSeconds = str_startswith(pRest, pMutedPrefixZh);
			pSuffix = pMutedSuffixZh;
		}
		const char *pEnd = nullptr;
		return pSeconds != nullptr && ParsePositiveSeconds(pSeconds, Seconds, &pEnd) && str_comp(pEnd, pSuffix) == 0;
	}
}

inline EHudMediaIslandMuteMessage QmHudParseSpamProtectionMute(const char *pText, const char *pMainName, const char *pDummyName, int &Seconds)
{
	Seconds = 0;
	if(pText == nullptr)
		return EHudMediaIslandMuteMessage::NONE;

	// 服务端禁言提示已中文化（你在接下来的 %d 秒内不能发言。），中英并列匹配；
	// 初始聊天延迟提示（本服务器有初始聊天延迟…）在两种语言下都不算禁言，与英文侧行为一致。
	constexpr const char *pRemainingPrefix = "You are not permitted to talk for the next ";
	constexpr const char *pRemainingPrefixZh = "你在接下来的 ";
	constexpr const char *pRemainingSuffix = " seconds.";
	constexpr const char *pRemainingSuffixZh = " 秒内不能发言。";

	const char *pSeconds = str_startswith(pText, pRemainingPrefix);
	const char *pRemainingSuffixUsed = pRemainingSuffix;
	if(pSeconds == nullptr)
	{
		pSeconds = str_startswith(pText, pRemainingPrefixZh);
		pRemainingSuffixUsed = pRemainingSuffixZh;
	}
	if(pSeconds != nullptr)
	{
		const char *pEnd = nullptr;
		if(HudMediaIslandDetail::ParsePositiveSeconds(pSeconds, Seconds, &pEnd) && str_comp(pEnd, pRemainingSuffixUsed) == 0)
			return EHudMediaIslandMuteMessage::REMAINING;
		Seconds = 0;
		return EHudMediaIslandMuteMessage::NONE;
	}

	if(HudMediaIslandDetail::ParseSpamBroadcastForName(pText, pMainName, Seconds) || HudMediaIslandDetail::ParseSpamBroadcastForName(pText, pDummyName, Seconds))
		return EHudMediaIslandMuteMessage::SPAM_BROADCAST;
	Seconds = 0;
	return EHudMediaIslandMuteMessage::NONE;
}

inline float QmHudTopEffectY(float DefaultY, float EffectHeight, float EffectLeft, float EffectRight, const CUIRect &IslandRect, bool IslandRectValid, float Gap = 3.0f)
{
	if(!IslandRectValid)
		return DefaultY;

	const float IslandRight = IslandRect.x + IslandRect.w;
	const float IslandBottom = IslandRect.y + IslandRect.h;
	const bool HorizontallyOverlaps = EffectRight > IslandRect.x && EffectLeft < IslandRight;
	const bool VerticallyOverlaps = DefaultY + EffectHeight > IslandRect.y && DefaultY < IslandBottom;
	if(!HorizontallyOverlaps || !VerticallyOverlaps)
		return DefaultY;

	return std::max(DefaultY, IslandBottom + Gap);
}

inline bool QmHudMediaIslandTrackInputHasMeaningfulIdentity(const SHudMediaIslandTrackInput &Input)
{
	return (Input.m_pTitle != nullptr && Input.m_pTitle[0] != '\0') ||
	       (Input.m_pArtist != nullptr && Input.m_pArtist[0] != '\0') ||
	       (Input.m_pAlbum != nullptr && Input.m_pAlbum[0] != '\0');
}

inline bool QmHudMediaIslandTrackChanged(const SHudMediaIslandTrackSnapshot &Current, const SHudMediaIslandTrackInput &Next)
{
	if(!Current.HasMeaningfulIdentity() || !QmHudMediaIslandTrackInputHasMeaningfulIdentity(Next))
		return false;

	return Current.m_SessionGeneration != Next.m_SessionGeneration ||
	       str_comp(Current.m_aTitle, Next.m_pTitle ? Next.m_pTitle : "") != 0 ||
	       str_comp(Current.m_aArtist, Next.m_pArtist ? Next.m_pArtist : "") != 0 ||
	       str_comp(Current.m_aAlbum, Next.m_pAlbum ? Next.m_pAlbum : "") != 0;
}

inline EHudMediaIslandTrackUpdate QmHudMediaIslandUpdateTrackSnapshots(
	SHudMediaIslandTrackSnapshot &Current,
	SHudMediaIslandTrackSnapshot &Outgoing,
	bool &HasTrackIdentity,
	bool &TrackTransitionActive,
	bool &TrackTransitionNeedsNodeReset,
	int64_t &TrackTransitionStartTick,
	int64_t Now,
	const SHudMediaIslandTrackInput &Next)
{
	if(!HasTrackIdentity || !Current.HasMeaningfulIdentity())
	{
		Current.SetFrom(Next);
		Outgoing.Reset();
		HasTrackIdentity = true;
		TrackTransitionActive = false;
		TrackTransitionNeedsNodeReset = false;
		TrackTransitionStartTick = 0;
		return EHudMediaIslandTrackUpdate::FIRST_IDENTITY;
	}

	if(!QmHudMediaIslandTrackInputHasMeaningfulIdentity(Next))
		return EHudMediaIslandTrackUpdate::NONE;

	if(!QmHudMediaIslandTrackChanged(Current, Next))
	{
		const bool CoverChanged = Current.m_AlbumArtGeneration != Next.m_AlbumArtGeneration &&
					  (Current.m_HasCover || Next.HasValidCover());
		if(!CoverChanged)
		{
			Current.SetFrom(Next);
			return EHudMediaIslandTrackUpdate::NONE;
		}

		// 封面在切歌动画中到达时，继续淡出上一首的封面。
		const bool KeepOutgoingCover = TrackTransitionActive && Outgoing.m_HasCover && !Current.m_HasCover;
		if(!KeepOutgoingCover)
			Outgoing.CopyCoverFrom(Current);
		Current.SetFrom(Next);
		TrackTransitionActive = true;
		return KeepOutgoingCover ? EHudMediaIslandTrackUpdate::COVER_ARRIVED_DURING_FADE : EHudMediaIslandTrackUpdate::COVER_CHANGED;
	}

	Outgoing = Current;
	Current.SetFrom(Next);
	TrackTransitionActive = true;
	TrackTransitionNeedsNodeReset = true;
	TrackTransitionStartTick = Now;
	return EHudMediaIslandTrackUpdate::TRACK_CHANGED;
}

// 无媒体播放时的左翼三等分智能补位规划：
// 在计时器居中锚定的前提下，当媒体播放关闭时按优先级把最轻量的信息分流至左翼，
// 避免左翼空置导致灵动岛向右偏沉。
struct SHudMediaIslandLeftWingPlan
{
	bool m_TeamOnLeft = false;
	bool m_FrozenOnLeft = false;
	bool m_RecordingOnLeft = false;
	bool m_MapProgressOnLeft = false;
	bool m_SignalSplitLeft = false;

	bool HasNonMediaLeftContent() const
	{
		return m_TeamOnLeft || m_FrozenOnLeft || m_RecordingOnLeft || m_MapProgressOnLeft || m_SignalSplitLeft;
	}
};

inline SHudMediaIslandLeftWingPlan QmHudMediaIslandPlanLeftWing(
	bool HasMediaState,
	bool ShowTeam,
	bool ShowFrozenSummary,
	bool ShowRecordingStatus,
	bool ShowMapProgress,
	bool ShowInfoStack,
	bool HasTimer)
{
	SHudMediaIslandLeftWingPlan Plan;
	Plan.m_TeamOnLeft = ShowTeam;
	if(HasMediaState)
		return Plan;

	Plan.m_FrozenOnLeft = ShowFrozenSummary;
	Plan.m_RecordingOnLeft = !Plan.m_TeamOnLeft && !Plan.m_FrozenOnLeft && ShowRecordingStatus;
	Plan.m_MapProgressOnLeft = !Plan.m_TeamOnLeft && !Plan.m_FrozenOnLeft && !Plan.m_RecordingOnLeft && ShowMapProgress;
	Plan.m_SignalSplitLeft = !Plan.m_TeamOnLeft && !Plan.m_FrozenOnLeft && !Plan.m_RecordingOnLeft &&
				 !Plan.m_MapProgressOnLeft && ShowInfoStack && HasTimer;
	return Plan;
}

// 左栏完全空闲时才补位。计时器固定在屏幕中心，左右两侧必须分别留在屏幕内。
inline float QmHudMediaIslandLogoWidth(bool Enabled, bool HasLeftContent, bool HasTimer, float TimerWidth, float StatusWidth, float MaxWidth, float Gap)
{
	if(!Enabled || HasLeftContent || (!HasTimer && StatusWidth <= 0.0f))
		return 0.0f;
	constexpr float MinWidth = QmHudMediaIslandScaled(QmHudMediaIslandBaseHeight);
	const float Available = (HasTimer ? (MaxWidth - TimerWidth) * 0.5f : MaxWidth - StatusWidth) - Gap;
	if(Available < MinWidth)
		return 0.0f;
	// 只剩计时器时留一个图标位。存在右栏时按右栏宽度配平。
	const float Preferred = std::clamp(StatusWidth, MinWidth, QmHudMediaIslandScaled(ui_token::island_logo::MAX_WIDTH));
	return std::min(Preferred, Available);
}

struct SHudMediaIslandLogoLayout
{
	CUIRect m_Icon{};
	float m_LabelX = 0.0f;
	bool m_ShowLabel = false;
	float m_Alpha = 0.0f;
};

inline SHudMediaIslandLogoLayout QmHudMediaIslandLogoLayout(const CUIRect &Slot, float LabelWidth, double Seconds, int MotionLevel)
{
	using namespace ui_token::island_logo;
	constexpr float Icon = QmHudMediaIslandScaled(ICON_SIZE);
	constexpr float Gap = QmHudMediaIslandScaled(LABEL_GAP);
	constexpr float MaxIcon = Icon * (1.0f + BREATH_SCALE);
	if(Slot.w < MaxIcon || Slot.h < MaxIcon)
		return {};
	const float Wave = MotionLevel >= 2 ? static_cast<float>(std::sin(2.0 * pi * std::fmod(Seconds, BREATH_SECONDS) / BREATH_SECONDS)) : 0.0f;
	const float Size = Icon * (1.0f + BREATH_SCALE * Wave);
	const bool ShowLabel = LabelWidth > 0.0f && MaxIcon + Gap + LabelWidth <= Slot.w;
	const float TextSpace = ShowLabel ? Gap + LabelWidth : 0.0f;
	const vec2 Center = Slot.Center() - vec2(TextSpace * 0.5f, 0.0f);
	const CUIRect IconRect{Center.x - Size * 0.5f, Center.y - Size * 0.5f, Size, Size};
	return {IconRect, Center.x + MaxIcon * 0.5f + Gap, ShowLabel, OPACITY + BREATH_OPACITY * Wave};
}

// 无媒体展开且左右翼宽度差在视觉容差内时，将较窄一翼轻度补齐至同宽，让居中计时器保持左右对称。
inline void QmHudMediaIslandEqualizeWingWidths(
	bool HasMediaState,
	bool TrackDetailsExpanded,
	bool HasTimer,
	bool HasLeftContent,
	float &LeftWidth,
	float &RightWidth)
{
	if(HasMediaState || TrackDetailsExpanded || !HasTimer || !HasLeftContent || RightWidth <= 0.0f)
		return;
	constexpr float SymmetryThreshold = QmHudMediaIslandScaled(28.0f);
	if(std::abs(LeftWidth - RightWidth) <= SymmetryThreshold)
	{
		const float EqualWidth = std::max(LeftWidth, RightWidth);
		LeftWidth = EqualWidth;
		RightWidth = EqualWidth;
	}
}

struct SHudMediaIslandLeftWingLayout
{
	float m_DetailX;
	float m_TeamX;
	bool m_ShowDetail;
	bool m_ShowTeam;
};

// 切换观战目标时左栏可能还在展开。先居中能放下的内容，容得下队伍时再将两项一起居中。
inline SHudMediaIslandLeftWingLayout QmHudMediaIslandLeftWingLayout(float Left, float Right, float DetailWidth, float Gap, float TeamWidth)
{
	const float Width = std::max(0.0f, Right - Left);
	const bool ShowDetail = DetailWidth > 0.0f && DetailWidth <= Width;
	const float TeamOffset = ShowDetail ? DetailWidth + Gap : 0.0f;
	const bool ShowTeam = TeamWidth > 0.0f && TeamOffset + TeamWidth <= Width;
	const float GroupWidth = ShowTeam ? TeamOffset + TeamWidth : (ShowDetail ? DetailWidth : 0.0f);
	const float GroupX = Left + (Width - GroupWidth) * 0.5f;
	return {GroupX, GroupX + TeamOffset, ShowDetail, ShowTeam};
}

// 胶囊纵向舒展（例如展开投票面板）时，将圆角从默认半高平滑放大至卡片圆角，避免高胶囊显生硬。
inline float QmHudMediaIslandExpandedRadius(float BaseRadius, float ExpandedRadius, float BaseHeight, float CurrentHeight)
{
	const float ExpandSpan = QmHudMediaIslandScaled(22.0f);
	const float Blend = QmHudMediaIslandLiquidSmoothStep((CurrentHeight - BaseHeight) / ExpandSpan);
	return BaseRadius + (ExpandedRadius - BaseRadius) * Blend;
}

// 胶囊纵向舒展使外框圆角放大到 SurfaceRadius 时，顶行向内同步收进 SurfaceRadius - BaseRadius：
// 左上角圆形封面的圆心始终落在 (IslandX + SurfaceRadius, IslandY + SurfaceRadius)，
// 与外框大圆角保持严格同心（四周弧线间隙恒为 SurfaceRadius - CoverRadius），无需把外圆角缩扁。
inline float QmHudMediaIslandHeaderCornerInset(float BaseRadius, float SurfaceRadius, bool HasHeaderRow)
{
	return HasHeaderRow ? std::max(0.0f, SurfaceRadius - BaseRadius) : 0.0f;
}

inline float QmHudMediaIslandTargetHeaderCornerInset(float BaseRadius, float ExpandedRadius, float BaseHeight, float BaseTargetHeight, bool HasHeaderRow)
{
	if(!HasHeaderRow || ExpandedRadius <= BaseRadius || BaseTargetHeight <= BaseHeight)
		return 0.0f;
	// 求解 Inset = ExpandedRadius(BaseTargetHeight + Inset) - BaseRadius 的不动点，
	// 使目标总高与稳态 SurfaceRadius 严格一致（映射斜率上限 < 0.2，4 次迭代已达亚像素精度）。
	float Inset = 0.0f;
	for(int i = 0; i < 4; ++i)
		Inset = std::max(0.0f, QmHudMediaIslandExpandedRadius(BaseRadius, ExpandedRadius, BaseHeight, BaseTargetHeight + Inset) - BaseRadius);
	return Inset;
}

// 投票理由判定：空串、纯空白与默认占位（如队伍练习模式投票）均视为无理由，隐藏理由胶囊把空间让给标题。
inline bool QmHudIslandVoteHasReason(const char *pReason, const char *pLocalizedDefault = nullptr)
{
	if(pReason == nullptr)
		return false;
	const char *pCursor = pReason;
	while(*pCursor == ' ' || *pCursor == '\t' || *pCursor == '\r' || *pCursor == '\n')
		++pCursor;
	if(*pCursor == '\0')
		return false;
	if(str_comp_nocase(pCursor, "No reason given") == 0)
		return false;
	if(pLocalizedDefault != nullptr && pLocalizedDefault[0] != '\0' && str_comp(pCursor, pLocalizedDefault) == 0)
		return false;
	return true;
}

struct SHudIslandVoteRows
{
	bool m_Standalone = false;
	float m_VoteTopY = 0.0f;
	float m_VoteBlockHeight = 0.0f;
	float m_TargetIslandHeight = 0.0f;
	float m_TargetBottomHeight = 0.0f;
};

// 灵动岛总开关关闭时，可见区域与 HUD 避让都必须清空。
inline bool QmHudMediaIslandVisible(bool IslandEnabled, bool FrameCacheVisible, bool SwapSliceActive, bool VoteVisible)
{
	return IslandEnabled && (FrameCacheVisible || SwapSliceActive || VoteVisible);
}

inline float QmHudMediaIslandAvoidanceRight(bool IslandEnabled, float AvoidanceRight)
{
	return IslandEnabled ? AvoidanceRight : 0.0f;
}

inline SHudIslandVoteRows QmHudIslandVoteRows(
	bool ShowVotePanel,
	bool ShowTopRow,
	bool ShowMapProgressRow,
	bool ShowLyricsRow,
	bool SwapSliceActive,
	float BaseIslandHeight,
	float NonVoteBottomHeight,
	float VoteExpandedHeight,
	float VoteCompactHeight,
	float CompactProgress)
{
	SHudIslandVoteRows Result;
	const float ClampedCompact = std::clamp(CompactProgress, 0.0f, 1.0f);
	Result.m_VoteBlockHeight = ShowVotePanel ? (VoteExpandedHeight + (VoteCompactHeight - VoteExpandedHeight) * ClampedCompact) : 0.0f;
	Result.m_Standalone = ShowVotePanel && !ShowTopRow && !ShowMapProgressRow && !ShowLyricsRow && !SwapSliceActive;
	Result.m_VoteTopY = Result.m_Standalone ? QmHudMediaIslandScaled(1.2f) : (BaseIslandHeight + NonVoteBottomHeight);
	Result.m_TargetBottomHeight = NonVoteBottomHeight + (ShowVotePanel ? (Result.m_VoteBlockHeight + QmHudMediaIslandScaled(2.0f)) : 0.0f);
	Result.m_TargetIslandHeight = Result.m_Standalone ?
					      std::max(BaseIslandHeight, Result.m_VoteBlockHeight + QmHudMediaIslandScaled(3.0f)) :
					      (BaseIslandHeight + Result.m_TargetBottomHeight);
	return Result;
}

#endif
