#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_TITLE_BADGE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_TITLE_BADGE_H

#include "qm_title_appearance.h"

#include <engine/textrender.h>

#include <game/client/QmUi/QmBadgeGeometry.h>
#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/ui_rect.h>

#include <cstdint>
#include <string>
#include <vector>

inline constexpr float QM_TITLE_TEXT_WAVE_AMPLITUDE = 0.08f;
inline constexpr float QM_TITLE_TEXT_WAVE_FPS = 30.0f;

// 文字、带底板头衔和 Dev 徽章共用行高。无头衔时宽度为零，只保留纵向空间。
inline vec2 QmNameplateTitleSlot(float NameFontSize, int ScalePercent, bool Wave, float Width)
{
	const float Height = QmNameplateTitleHeight(NameFontSize, ScalePercent);
	return vec2(Width, Wave ? Height * (1.0f + 2.0f * QM_TITLE_TEXT_WAVE_AMPLITUDE) : Height);
}

std::string QmTitleDisplayText(const char *pTitle, const SQmTitleAppearance &Appearance);
// 缓存 UTF-8 字节边界和原始渐变。字号、屏幕映射、波动及掠光不属于静态数据。
class CQmTitleTextRun
{
	struct SEdge
	{
		int m_Byte;
		ColorRGBA m_Color;
	};
	std::string m_Text;
	SQmTitleAppearance m_Appearance;
	std::vector<SEdge> m_vEdges;
	void Rebuild(const char *pText, const SQmTitleAppearance &Appearance);

public:
	bool Matches(const char *pText, const SQmTitleAppearance &Appearance) const { return pText && m_Text == pText && m_Appearance == Appearance; }
	void Apply(CTextCursor &Cursor, const char *pText, const SQmTitleAppearance &Appearance, bool Wave, double Time);
};

void QmPrepareTitleTextCursor(CTextCursor &Cursor, const char *pDisplayText, const SQmTitleAppearance &Appearance, bool Wave, double Time);
CUIRect QmMeasureTitleText(ITextRender &TextRender, const char *pText, float FontSize);

inline int QmTitleTextFrame(const SQmTitleAppearance &Appearance, bool Wave, double Time)
{
	return Wave || Appearance.m_TextShimmer ? static_cast<int>(Time * QM_TITLE_TEXT_WAVE_FPS) : -1;
}
void QmRenderTitleText(ITextRender &TextRender, const STextContainerIndex &Index, const CUIRect &Rect,
	const CUIRect &VisualBounds, const SQmTitleAppearance &Appearance, float Alpha);

// 聊天前缀作为一个整体换行。文字款使用正文字号和字宽，胶囊还要给图标和内边距留位。
inline CUIRect QmLayoutTitleBadge(CTextCursor &Cursor, float LabelWidth, const SQmTitleAppearance &Appearance = {})
{
	const float LineFontSize = Cursor.m_AlignedFontSize > 0.0f ? Cursor.m_AlignedFontSize : Cursor.m_FontSize;
	vec2 Size = Appearance.m_BackdropEnabled ?
			    QmTitleBadgeSize(LabelWidth, QmTitleBadgeLabelFontSize(Cursor.m_FontSize), Appearance.m_ShowLogo) :
			    vec2(LabelWidth, Cursor.m_FontSize);
	float Advance = Size.x + Cursor.m_FontSize * 0.15f;
	if(Cursor.m_LineWidth > 0.0f && Advance > 0.0f)
	{
		if(Cursor.m_X > Cursor.m_StartX && Cursor.m_X - Cursor.m_StartX + Advance > Cursor.m_LineWidth)
		{
			Cursor.m_LongestLineWidth = std::max(Cursor.m_LongestLineWidth, Cursor.m_X - Cursor.m_StartX);
			Cursor.m_X = Cursor.m_StartX;
			Cursor.m_Y += LineFontSize + (Cursor.m_AlignedFontSize > 0.0f ? Cursor.m_AlignedLineSpacing : Cursor.m_LineSpacing);
			++Cursor.m_LineCount;
		}
		const float Scale = std::min(1.0f, Cursor.m_LineWidth / Advance);
		Size *= Scale;
		Advance *= Scale;
	}
	const CUIRect Rect{Cursor.m_X, Cursor.m_Y + (LineFontSize - Size.y) * 0.5f, Size.x, Size.y};
	Cursor.m_X += Advance;
	Cursor.m_LongestLineWidth = std::max(Cursor.m_LongestLineWidth, Cursor.m_X - Cursor.m_StartX);
	Cursor.m_MaxCharacterHeight = std::max(Cursor.m_MaxCharacterHeight, Size.y);
	return Rect;
}

inline CUIRect QmTitleBadgeVisualBounds(const CTextCursor &Cursor)
{
	if(!Cursor.m_HasVisualBoundingBox)
		return {0.0f, 0.0f, Cursor.m_LongestLineWidth, Cursor.Height()};
	return {Cursor.m_VisualLeft - Cursor.m_StartX, Cursor.m_VisualTop - Cursor.m_StartY,
		Cursor.m_VisualRight - Cursor.m_VisualLeft, Cursor.m_VisualBottom - Cursor.m_VisualTop};
}

// 用可见字形边界居中，右侧舞台和围巾兔始终有独立空间。
inline vec2 QmTitleBadgeTextPosition(const CUIRect &Rect, const CUIRect &VisualBounds, const SQmTitleAppearance &Appearance = {})
{
	const float Scale = Rect.h / QM_TITLE_BADGE_HEIGHT;
	const float Left = Appearance.m_BackdropEnabled ? QmTitleBadgeLeftPad(Appearance.m_ShowLogo) * Scale : 0.0f;
	const float Right = Appearance.m_BackdropEnabled ? QM_TITLE_BADGE_STAGE_WIDTH * Scale : 0.0f;
	const float Lift = Appearance.m_BackdropEnabled && Appearance.m_BackdropShape == EQmTitleBackdropShape::HORIZON ? Scale : 0.0f;
	return {Rect.x + Left + (Rect.w - Left - Right - VisualBounds.w) * 0.5f - VisualBounds.x,
		Rect.y + (Rect.h - VisualBounds.h) * 0.5f - VisualBounds.y - Lift};
}

struct SQmTitleBadgePlacement
{
	CUIRect m_Rect;
	SQmTitleAppearance m_Appearance;
	STextContainerIndex m_TextContainerIndex;
	CUIRect m_TextVisualBounds{};
	std::string m_DisplayText;
	uint32_t m_SweepSeed = 0;

	void UpdateText(ITextRender &TextRender, const char *pText, bool Wave, double Time);
	void DeleteText(ITextRender *pTextRender);

private:
	int m_LastFrame = -2;
	bool m_LastWave = false;
	float m_LastHeight = 0.0f;
	STextContainerLayout m_LastLayout;
	CQmTitleTextRun m_TextRun;
};

class CQmTitleBadge
{
	CQmBadgeGeometry m_Logo{EQmBadgeGeometry::LOGO};
	IGraphics::CTextureHandle m_LogoDistance;
	uint32_t m_LogoGraphicsVersion = 0;
	bool RenderDistanceLogo(IGraphics *pGraphics, const CUIRect &Rect, ColorRGBA Color) const;

public:
	void Init(IGraphics *pGraphics);
	void Shutdown(IGraphics *pGraphics);
	void RenderLogo(IGraphics *pGraphics, const CUIRect &Rect, ColorRGBA Color) const;
	void RenderSurface(IGraphics *pGraphics, const CUIRect &Rect, const SQmTitleAppearance &Appearance, float Alpha, double TimeSec) const;
	void RenderSweepOverlay(IGraphics *pGraphics, const CUIRect &Rect, const SQmTitleAppearance &Appearance, float Alpha, double TimeSec, uint32_t SweepSeed) const;
	void Render(IGraphics *pGraphics, ITextRender *pTextRender, const SQmTitleBadgePlacement &Placement, float Alpha, vec2 Offset, double TimeSec, double SweepTimeSec) const;
};

#endif
