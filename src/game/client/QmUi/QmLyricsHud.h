#ifndef GAME_CLIENT_QMUI_QMLYRICSHUD_H
#define GAME_CLIENT_QMUI_QMLYRICSHUD_H

#include "UiTokens.h"

#include <base/str.h>

#include <engine/graphics.h>

#include <game/client/ui_rect.h>

#include <algorithm>
#include <cmath>

class CHudEditor;
class ITextRender;

struct SQmLyricsIslandVisibility
{
	double m_PausedSeconds = 0.0;
	float m_Presence = 0.0f;
	float m_Position = 0.0f;
	float m_Velocity = 0.0f;
	bool m_WasPlaying = false;
	bool m_TargetVisible = false;
	int m_CachedRowCount = 0;
	char m_aaCachedRows[2][1024]{};
	float m_CachedProgress = -1.0f;

	void CacheRows(const char *const *ppRows, int Count, float Progress)
	{
		if(Count <= 0 || !ppRows || !ppRows[0] || !ppRows[0][0])
			return;
		m_CachedRowCount = Count > 1 && ppRows[1] && ppRows[1][0] ? 2 : 1;
		for(int i = 0; i < m_CachedRowCount; ++i)
			if(str_comp(m_aaCachedRows[i], ppRows[i]) != 0)
				str_copy(m_aaCachedRows[i], ppRows[i]);
		m_CachedProgress = Progress;
	}

	void Update(bool HasLyrics, bool MediaPlaying, bool EditorActive, float Dt, int MotionLevel)
	{
		Dt = std::clamp(Dt, 0.0f, 0.1f);
		m_WasPlaying = MediaPlaying;
		if(EditorActive || !HasLyrics || MediaPlaying)
			m_PausedSeconds = 0.0;
		else
			m_PausedSeconds += Dt;
		m_TargetVisible = EditorActive || (HasLyrics && m_PausedSeconds < ui_token::lyrics_island::PAUSE_AUTO_HIDE_SECONDS);
		const float Target = m_TargetVisible ? 1.0f : 0.0f;
		if(MotionLevel > 0 && (m_Position != Target || m_Velocity != 0.0f))
			QmSpringAdvance(m_Position, m_Velocity, Target,
				m_TargetVisible ? SUiSpringConfig::FromResponse(0.39f, 0.78f) : SUiSpringConfig::FromResponse(0.28f, 1.0f), Dt);
		if(MotionLevel <= 0 || (std::abs(m_Position - Target) < 0.001f && std::abs(m_Velocity) < 0.02f))
		{
			m_Position = Target;
			m_Velocity = 0.0f;
		}
		m_Presence = std::clamp(m_Position, 0.0f, 1.0f);
		if(!HasLyrics && !m_TargetVisible && m_Presence <= 0.005f)
			m_CachedRowCount = 0;
	}
};

// 当前歌词的播放进度决定长句视口；短句保持居中，未知进度停在开头。
inline float QmLyricsScrollOffset(float TextWidth, float ViewWidth, float Progress)
{
	if(TextWidth <= ViewWidth || ViewWidth <= 0.0f || !std::isfinite(Progress) || Progress < 0.0f)
		return 0.0f;
	return std::clamp(TextWidth * std::clamp(Progress, 0.0f, 1.0f) - ViewWidth * 0.5f, 0.0f, TextWidth - ViewWidth);
}

inline CUIRect QmLyricsHudAnchor(const CUIRect &MainRect, const CUIRect &TransformRect, const CUIRect &TargetRect)
{
	const float Scale = TransformRect.w > 0.0f ? TargetRect.w / TransformRect.w : 1.0f;
	return {TargetRect.x + (MainRect.x - TransformRect.x) * Scale,
		TargetRect.y + (MainRect.y - TransformRect.y) * Scale, MainRect.w * Scale, MainRect.h * Scale};
}

inline CUIRect QmLyricsIslandLayout(const CUIRect &MainRect, float ScreenWidth, float ScreenHeight, int RowCount, bool FollowWidth = true)
{
	const float Width = FollowWidth ? std::max(0.0f, MainRect.w) : std::min(105.0f, std::max(0.0f, ScreenWidth - 7.0f));
	const float Height = std::min(3.5f + 4.9f * std::clamp(RowCount, 1, 2), std::max(0.0f, ScreenHeight));
	const float X = FollowWidth ? MainRect.x : std::clamp(MainRect.x + MainRect.w * 0.5f - Width * 0.5f, 0.0f, std::max(0.0f, ScreenWidth - Width));
	const float Y = std::clamp(MainRect.y + MainRect.h + 3.5f, 0.0f, std::max(0.0f, ScreenHeight - Height));
	return {X, Y, Width, Height};
}

void QmRenderLyricsRows(IGraphics &Graphics, ITextRender &TextRender, const CUIRect &Rect,
	const char *const *ppRows, int RowCount, float FontSize, ColorRGBA Color, float Progress);

// 显隐弹簧收敛时会把位置设为精确的 1，过冲期间仍保留亚像素绘制。
inline bool QmLyricsIslandTextIsAnimating(float Presence)
{
	return Presence != 1.0f;
}

void QmRenderLyricsIsland(IGraphics &Graphics, ITextRender &TextRender, CHudEditor &Editor,
	const CUIRect &Anchor, float ScreenWidth, float ScreenHeight, const char *const *ppRows, int RowCount,
	float Progress, IGraphics::CRenderTargetHandle Backdrop, float Presence = 1.0f);

#endif
