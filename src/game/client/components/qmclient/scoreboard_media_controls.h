#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_MEDIA_CONTROLS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_MEDIA_CONTROLS_H

#include <base/math.h>

#include <engine/graphics.h>

#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/qmclient/scoreboard_footer.h>
#include <game/client/ui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

class CSystemMediaControls;
class CLxMusicIntegration;
class CTooltips;

inline constexpr float QmScoreboardMediaCardHeight = QmScoreboardFooterMediaHeight;
inline constexpr float QmScoreboardMediaCardMaxWidth = 520.0f;
inline constexpr float QmScoreboardMediaCardButtonSize = 24.0f;
inline constexpr float QmScoreboardMediaCardButtonGap = 4.0f;
inline constexpr float QmScoreboardMediaLyricGap = 12.0f;
inline constexpr float QmScoreboardMediaMinLyricWidth = 48.0f;

// 标题右侧放歌词时，优先保留标题自然宽度；标题过长则给歌词留出最小宽度并让标题省略。
inline float QmScoreboardMediaTitleWidth(float NaturalTitleWidth, float RowWidth, bool HasLyric)
{
	if(RowWidth <= 0.0f)
		return 0.0f;
	if(!HasLyric)
		return std::min(NaturalTitleWidth, RowWidth);
	const float Reserved = QmScoreboardMediaMinLyricWidth + QmScoreboardMediaLyricGap;
	const float Available = RowWidth > Reserved ? RowWidth - Reserved : 0.0f;
	const float TitleWidth = std::min(NaturalTitleWidth, Available);
	return TitleWidth > 0.0f ? TitleWidth : RowWidth;
}

inline float QmScoreboardMediaCardWidth(float AvailableWidth)
{
	return std::clamp(AvailableWidth, 0.0f, QmScoreboardMediaCardMaxWidth);
}

inline float QmScoreboardMediaVolumeAt(float MouseX, const CUIRect &Track)
{
	return Track.w > 0.0f ? std::clamp((MouseX - Track.x) / Track.w, 0.0f, 1.0f) : 0.0f;
}

inline int64_t QmScoreboardMediaSeekMsAt(float MouseX, const CUIRect &Track, int64_t DurationMs)
{
	if(DurationMs <= 0)
		return 0;
	const float Ratio = Track.w > 0.0f ? std::clamp((MouseX - Track.x) / Track.w, 0.0f, 1.0f) : 0.0f;
	return (int64_t)std::llround(static_cast<double>(DurationMs) * Ratio);
}

inline float QmScoreboardMediaWheelVolume(float Volume, float WheelDelta)
{
	if(WheelDelta == 0.0f)
		return Volume;
	// 滚轮按显示的百分比微调，忽略列表滚动的 Alt 加速。
	const int Percent = round_to_int(Volume * 100.0f) + (WheelDelta > 0.0f ? 1 : -1);
	return std::clamp(Percent, 0, 100) / 100.0f;
}

inline int64_t QmScoreboardMediaInterpolatedPositionMs(int64_t PositionMs, int64_t UpdatedTick, double PlaybackRate, bool Playing,
	int64_t NowTick, int64_t TickFrequency, int64_t DurationMs)
{
	int64_t Position = PositionMs;
	if(Playing && UpdatedTick > 0 && TickFrequency > 0 && NowTick > UpdatedTick)
	{
		const double ElapsedMs = static_cast<double>(NowTick - UpdatedTick) * 1000.0 / static_cast<double>(TickFrequency);
		const double Rate = PlaybackRate > 0.0 && std::isfinite(PlaybackRate) ? PlaybackRate : 1.0;
		Position += (int64_t)std::llround(ElapsedMs * Rate);
	}
	Position = std::max<int64_t>(0, Position);
	if(DurationMs > 0)
		Position = std::min(Position, DurationMs);
	return Position;
}

struct SQmScoreboardMediaCardLayout
{
	CUIRect m_Cover{};
	CUIRect m_Title{};
	std::array<CUIRect, 3> m_aTransport{};
	CUIRect m_ProgressHit{};
	CUIRect m_TimeLabel{};
	CUIRect m_ProgressTrack{};
	CUIRect m_VolumeHit{};
	CUIRect m_VolumeLabel{};
	CUIRect m_VolumeTrack{};
	bool m_ShowTime = false;
	bool m_ShowVolume = false;
};

// 合并后的媒体卡：封面 + 标题 + 横向播放控制 + 可拖动进度条 + 音量条，全部收在同一张胶囊里。
inline SQmScoreboardMediaCardLayout QmScoreboardMediaCardLayout(const CUIRect &Card)
{
	SQmScoreboardMediaCardLayout Layout;
	if(Card.w <= 0.0f || Card.h <= 0.0f)
		return Layout;
	const float PadX = 8.0f;
	// 胶囊两端是半圆角：上排按钮贴着上弧，右侧必须按圆角收进量与直边留白叠加，
	// 否则控件右缘会切进圆角；左侧封面在垂直中部，直边留白即可对齐。
	const float Radius = Card.h * 0.5f;
	const float TopRowInset = 8.0f;
	const float CornerSpan = std::min(TopRowInset, Radius);
	const float CornerIntrusion = Radius - std::sqrt(std::max(0.0f, Radius * Radius - (Radius - CornerSpan) * (Radius - CornerSpan)));
	const float RightPad = PadX + CornerIntrusion;
	const float CoverSize = std::min(36.0f, std::max(0.0f, Card.h - 14.0f));
	Layout.m_Cover = {Card.x + PadX, Card.y + (Card.h - CoverSize) * 0.5f, CoverSize, CoverSize};
	const float ContentX = Layout.m_Cover.x + CoverSize + 10.0f;
	const float ContentW = std::max(0.0f, Card.x + Card.w - RightPad - ContentX);
	const float Row1Y = Card.y + 8.0f;
	const float Row1H = 18.0f;
	const float TransportW = 3.0f * QmScoreboardMediaCardButtonSize + 2.0f * QmScoreboardMediaCardButtonGap;
	const float TransportX = Card.x + Card.w - RightPad - TransportW;
	for(int i = 0; i < 3; ++i)
	{
		Layout.m_aTransport[i] = {TransportX + i * (QmScoreboardMediaCardButtonSize + QmScoreboardMediaCardButtonGap),
			Row1Y + (Row1H - QmScoreboardMediaCardButtonSize) * 0.5f, QmScoreboardMediaCardButtonSize, QmScoreboardMediaCardButtonSize};
	}
	Layout.m_Title = {ContentX, Row1Y, std::max(0.0f, ContentW - TransportW - 8.0f), Row1H};
	const float Row2Y = Card.y + 31.0f;
	const float Row2H = std::max(0.0f, Card.h - 31.0f - 7.0f);
	// 右侧音量区固定「音量文本 + 音量条」，与左侧进度区之间留出独立间隔。
	constexpr float SectionGap = 16.0f;
	constexpr float VolumeLabelW = 66.0f;
	const float VolumeW = ContentW >= 330.0f ? 162.0f : (ContentW >= 230.0f ? 128.0f : (ContentW >= 190.0f ? 112.0f : 0.0f));
	Layout.m_ShowVolume = VolumeW > 0.0f && Row2H > 0.0f;
	if(Layout.m_ShowVolume)
	{
		Layout.m_VolumeHit = {Card.x + Card.w - RightPad - VolumeW, Row2Y, VolumeW, Row2H};
		Layout.m_VolumeLabel = {Layout.m_VolumeHit.x, Row2Y, VolumeLabelW, Row2H};
		Layout.m_VolumeTrack = {Layout.m_VolumeLabel.x + VolumeLabelW + 4.0f, Row2Y + (Row2H - 4.0f) * 0.5f,
			std::max(0.0f, Layout.m_VolumeHit.w - VolumeLabelW - 4.0f), 4.0f};
	}
	const float ProgressW = std::max(0.0f, ContentW - (Layout.m_ShowVolume ? VolumeW + SectionGap : 0.0f));
	Layout.m_ProgressHit = {ContentX, Row2Y, ProgressW, Row2H};
	Layout.m_ShowTime = ProgressW >= 112.0f && Row2H > 0.0f;
	constexpr float TimeW = 72.0f;
	constexpr float TimeGap = 4.0f;
	if(Layout.m_ShowTime)
		Layout.m_TimeLabel = {ContentX, Row2Y, TimeW, Row2H};
	const float TrackX = ContentX + (Layout.m_ShowTime ? TimeW + TimeGap : 0.0f);
	Layout.m_ProgressTrack = {TrackX, Row2Y + (Row2H - 4.0f) * 0.5f,
		std::max(0.0f, ContentX + ProgressW - TrackX), 4.0f};
	return Layout;
}

struct SQmScoreboardMediaTimeRects
{
	CUIRect m_Current{};
	CUIRect m_Rest{};
};

// 当前时间单独成盒：右缘固定贴在斜杠/总时长盒左侧，数字宽度变化只让当前时间向左伸缩，
// 斜杠与总时长保持不动；总时长盒再整体右对齐到进度条左侧。
inline SQmScoreboardMediaTimeRects QmScoreboardMediaTimeRects(const CUIRect &Area, float CurrentWidth, float RestWidth)
{
	SQmScoreboardMediaTimeRects Rects;
	if(Area.w <= 0.0f)
		return Rects;
	const float Right = Area.x + Area.w;
	RestWidth = std::clamp(RestWidth, 0.0f, Area.w);
	Rects.m_Rest = {Right - RestWidth, Area.y, RestWidth, Area.h};
	const float Available = std::max(0.0f, Rects.m_Rest.x - Area.x);
	const float CurrentW = std::clamp(CurrentWidth, 0.0f, Available);
	Rects.m_Current = {Rects.m_Rest.x - CurrentW, Area.y, CurrentW, Area.h};
	return Rects;
}

struct SQmScoreboardMediaCardModel
{
	bool m_Valid = false;
	bool m_UseLx = false;
	bool m_Playing = false;
	char m_aTitle[128] = {};
	char m_aArtist[128] = {};
	int64_t m_PositionMs = 0;
	int64_t m_PositionUpdatedTick = 0;
	int64_t m_DurationMs = 0;
	double m_PlaybackRate = 1.0;
	bool m_CanPrev = false;
	bool m_CanPlay = false;
	bool m_CanPause = false;
	bool m_CanNext = false;
	bool m_CanSetVolume = false;
	bool m_CanSeek = false;
	float m_Volume = 0.0f;
	uint64_t m_VolumeGeneration = 0;
	bool m_HasLyric = false;
	char m_aLyric[256] = {};
	float m_LyricProgress = 1.0f;
	IGraphics::CTextureHandle m_Cover{};
};

class CQmScoreboardMediaControls
{
	CButtonContainer m_aButtons[3];
	char m_SeekId = 0;
	char m_VolumeId = 0;
	uint64_t m_VolumeGeneration = 0;
	float m_LocalVolume = 0.0f;
	int64_t m_LastVolumeRequest = 0;
	bool m_SeekPreview = false;
	int64_t m_LocalSeekMs = 0;
	int64_t m_SeekHoldUntil = 0;

public:
	void Cancel(CUi &Ui);
	// 合并系统媒体会话(封面/标题)与 LX Music 开放 API(音量/进度/控制能力)成一张卡的状态。
	bool FetchModel(CSystemMediaControls &Media, CLxMusicIntegration &LxMusic, bool SmtcEnabled, SQmScoreboardMediaCardModel &Model) const;
	void RenderCard(CUi &Ui, ITextRender &TextRender, CTooltips &Tooltips, CSystemMediaControls &Media, CLxMusicIntegration &LxMusic,
		const SQmScoreboardMediaCardModel &Model, const CUIRect &Card, bool Interactive, float Alpha, ColorRGBA Background, float CoverSpin);
};

#endif
