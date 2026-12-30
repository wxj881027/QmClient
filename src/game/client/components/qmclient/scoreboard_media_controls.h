#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_MEDIA_CONTROLS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_MEDIA_CONTROLS_H

#include <game/client/QmUi/UiTokens.h>
#include <game/client/ui.h>

#include <algorithm>
#include <array>
#include <cmath>

class CSystemMediaControls;
class CTooltips;

inline constexpr float QmScoreboardMediaRailWidth = 28.0f;
inline constexpr float QmScoreboardMediaRailHeight = 220.0f;
inline constexpr float QmScoreboardMediaButtonStep = QmScoreboardMediaRailWidth + ui_token::spacing::XS;
// 媒体条挂在计分板面板外侧：面板与条、条与屏幕之间各留一档常规间距。
inline constexpr float QmScoreboardMediaRailGap = ui_token::spacing::SM;
inline constexpr float QmScoreboardMediaRailScreenMargin = ui_token::spacing::SM;

// 面板让位宽度按「面板到媒体条 + 媒体条 + 媒体条到屏幕」整段计算，面板保持居中。
inline float QmScoreboardMediaReserveWidth()
{
	return QmScoreboardMediaRailGap + QmScoreboardMediaRailWidth + QmScoreboardMediaRailScreenMargin;
}

inline float QmScoreboardMediaMaxWidth(float ScreenWidth, bool HasMedia)
{
	return std::max(0.0f, ScreenWidth - (HasMedia ? 2.0f * QmScoreboardMediaReserveWidth() : 10.0f));
}

// Panel 是计分板面板矩形，不是已经内缩过的内容区：媒体条要落在面板右缘之外。
inline CUIRect QmScoreboardMediaRail(const CUIRect &Panel, const CUIRect &Screen)
{
	const float Top = std::clamp(Panel.y + std::max(0.0f, (Panel.h - QmScoreboardMediaRailHeight) * 0.5f), Screen.y + 5.0f,
		std::max(Screen.y + 5.0f, Screen.y + Screen.h - (QmScoreboardMediaRailHeight + 5.0f)));
	return {Panel.x + Panel.w + QmScoreboardMediaRailGap, Top, QmScoreboardMediaRailWidth, QmScoreboardMediaRailHeight};
}

inline float QmScoreboardMediaVolumeAt(float MouseY, const CUIRect &Track)
{
	return Track.h > 0.0f ? std::clamp(1.0f - (MouseY - Track.y) / Track.h, 0.0f, 1.0f) : 0.0f;
}

inline float QmScoreboardMediaWheelVolume(float Volume, float WheelDelta)
{
	if(WheelDelta == 0.0f)
		return Volume;
	// 滚轮按显示的百分比微调，忽略列表滚动的 Alt 加速。
	const int Percent = round_to_int(Volume * 100.0f) + (WheelDelta > 0.0f ? 1 : -1);
	return std::clamp(Percent, 0, 100) / 100.0f;
}

struct SQmScoreboardVolumeLayout
{
	CUIRect m_Area;
	CUIRect m_Label;
	CUIRect m_Hit;
	CUIRect m_Track;
};

inline SQmScoreboardVolumeLayout QmScoreboardVolumeLayout(const CUIRect &Rail)
{
	constexpr float ButtonsHeight = 3 * QmScoreboardMediaButtonStep;
	const CUIRect Area{Rail.x, Rail.y + ButtonsHeight, Rail.w, Rail.h - ButtonsHeight};
	const CUIRect Label{Area.x, Area.y + ui_token::spacing::XS, Area.w, ui_token::scoreboard_volume::LABEL_HEIGHT};
	const CUIRect Hit{Area.x, Label.y + Label.h, Area.w, Area.h - ui_token::spacing::XS - Label.h};
	// 两端留出可点击的余量，刻度中心和拖动映射共用同一段轨道。
	const CUIRect Track{Hit.x, Hit.y + ui_token::spacing::SM, Hit.w, Hit.h - 2.0f * ui_token::spacing::SM};
	return {Area, Label, Hit, Track};
}

struct SQmScoreboardVolumeScale
{
	struct STick
	{
		CUIRect m_Rect;
		float m_Alpha;
	};
	std::array<STick, ui_token::scoreboard_volume::TICK_COUNT> m_aTicks;
	CUIRect m_Marker;
};

inline SQmScoreboardVolumeScale QmScoreboardVolumeScale(const CUIRect &Track, float Volume, float Lift, bool Available)
{
	using namespace ui_token::scoreboard_volume;
	SQmScoreboardVolumeScale Scale{};
	const float Step = Track.h / (TICK_COUNT - 1);
	const float Position = std::clamp(Volume, 0.0f, 1.0f) * (TICK_COUNT - 1);
	const float MarkerWidth = MARKER_WIDTH + DRAG_EXTENSION * std::clamp(Lift, 0.0f, 1.0f);
	const auto Bar = [&](float Index, float Width, float Height) {
		return CUIRect{Track.x + (Track.w - Width) * 0.5f, Track.y + Track.h - Index * Step - Height * 0.5f, Width, Height};
	};
	if(Available)
		Scale.m_Marker = Bar(Position, MarkerWidth, MARKER_HEIGHT);
	for(int i = 0; i < TICK_COUNT; ++i)
	{
		const float Distance = std::abs(i - Position);
		// 相邻刻度向当前位置逐渐伸长。主刻度跟手移动，重叠的短刻度淡出，避免出现双峰。
		const float Weight = Available ? std::max(0.0f, 1.0f - Distance * Distance / (WAVE_RADIUS * WAVE_RADIUS)) : 0.0f;
		const float Width = TICK_WIDTH + (MarkerWidth - TICK_WIDTH - TICK_HEIGHT) * Weight * Weight;
		const float Clearance = Distance * Step - (MARKER_HEIGHT + TICK_HEIGHT) * 0.5f;
		const float Visibility = Available ? std::clamp(Clearance / (TICK_HEIGHT * 0.5f), 0.0f, 1.0f) : 1.0f;
		const float Alpha = Available && i < Position ? LIT_ALPHA : REST_ALPHA;
		Scale.m_aTicks[i] = {Bar(i, Width, TICK_HEIGHT), Alpha * Visibility};
	}
	return Scale;
}

class CQmScoreboardMediaControls
{
	CButtonContainer m_aButtons[3];
	char m_VolumeId = 0;
	uint64_t m_Generation = 0;
	float m_LocalVolume = 0.0f;
	int64_t m_LastRequest = 0;

public:
	void Cancel(CUi &Ui);
	// Panel 传计分板面板矩形；内容区已按面板圆角内缩，不能当作媒体条锚点。
	void Render(CUi &Ui, ITextRender &TextRender, CTooltips &Tooltips, CSystemMediaControls &Media, const CUIRect &Panel, bool Interactive, float Alpha, ColorRGBA Background);
};

#endif
