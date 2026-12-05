#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_GRADIENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_GRADIENT_H

#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmColorGradient.h>
#include <game/client/ui_rect.h>

enum class EQmChatGradientRole
{
	SYSTEM,
	CLIENT,
	HIGHLIGHT,
	TEAM,
	FRIEND,
	NORMAL,
};

inline SQmColorGradient QmChatGradientStyle(const CConfig &Config, EQmChatGradientRole Role, ColorRGBA Fallback)
{
	const char *pPalette = Config.m_ClMessageGradient;
	switch(Role)
	{
	case EQmChatGradientRole::SYSTEM: pPalette = Config.m_ClMessageSystemGradient; break;
	case EQmChatGradientRole::CLIENT: pPalette = Config.m_ClMessageClientGradient; break;
	case EQmChatGradientRole::HIGHLIGHT: pPalette = Config.m_ClMessageHighlightGradient; break;
	case EQmChatGradientRole::TEAM: pPalette = Config.m_ClMessageTeamGradient; break;
	case EQmChatGradientRole::FRIEND: pPalette = Config.m_ClMessageFriendGradient; break;
	case EQmChatGradientRole::NORMAL: break;
	}
	return SQmColorGradient::FromConfig(pPalette, Fallback, static_cast<int>(EQmGradientType::LINEAR), 15, 50, 50, 110, false);
}

inline CUIRect QmChatGradientBounds(const CTextCursor &Start, const CTextCursor &Measured)
{
	const bool Wrapped = Measured.m_LineCount > Start.m_LineCount;
	const float X = Wrapped ? Start.m_StartX : Start.m_X;
	const float Width = Wrapped ? Measured.m_LongestLineWidth : Measured.m_X - Start.m_X;
	const float Y = Measured.m_HasVisualBoundingBox ? Measured.m_VisualTop : Start.m_Y;
	const float Height = Measured.m_HasVisualBoundingBox ? Measured.m_VisualBottom - Measured.m_VisualTop :
							       Start.m_FontSize * (Measured.m_LineCount - Start.m_LineCount + 1);
	return {X, Y, std::max(0.0001f, Width), std::max(0.0001f, Height)};
}

// 上下文只借用到同步生成顶点结束；退出后恢复游标，译文标记和后续片段不会继承正文渐变。
class CQmChatGradientPaint
{
	CTextCursor &m_Cursor;
	CTextCursor::FColorSampler m_pfnPreviousSampler;
	const void *m_pPreviousContext;
	int m_PreviousColumns;
	int m_PreviousRows;
	SQmColorGradient m_Gradient;
	SQmGradientTextPaint m_Paint{};

public:
	CQmChatGradientPaint(ITextRender *pTextRender, CTextCursor &Cursor, const char *pText, const SQmColorGradient *pGradient) :
		m_Cursor(Cursor),
		m_pfnPreviousSampler(Cursor.m_pfnColorSampler),
		m_pPreviousContext(Cursor.m_pColorSamplerContext),
		m_PreviousColumns(Cursor.m_ColorSamplerColumns),
		m_PreviousRows(Cursor.m_ColorSamplerRows)
	{
		if(pGradient == nullptr || !pGradient->m_HasPalette || (pGradient->m_NumColors > 1 && pTextRender == nullptr) ||
			pText == nullptr || pText[0] == '\0' || (Cursor.m_Flags & TEXTFLAG_RENDER) == 0)
			return;
		m_Gradient = *pGradient;
		// 单色标也可保存透明度；均匀取色不需要重新测量整段文字。
		CUIRect Bounds = {0, 0, 1, 1};
		if(m_Gradient.m_NumColors > 1)
		{
			CTextCursor Measure = Cursor;
			Measure.m_Flags &= ~TEXTFLAG_RENDER;
			Measure.m_pfnColorSampler = nullptr;
			Measure.m_pColorSamplerContext = nullptr;
			Measure.m_CalculateVisualBoundingBox = true;
			Measure.m_HasVisualBoundingBox = false;
			Measure.m_LongestLineWidth = 0.0f;
			pTextRender->TextEx(&Measure, pText);
			Bounds = QmChatGradientBounds(Cursor, Measure);
		}
		m_Paint = {&m_Gradient, Bounds.TopLeft(), Bounds.Size(), 1.0f};
		const auto Grid = m_Gradient.m_NumColors == 1 ? std::array<int, 2>{1, 1} : QmGradientTextGrid(m_Gradient, Bounds.Size(), Cursor.m_FontSize);
		Cursor.m_pfnColorSampler = SQmGradientTextPaint::Sample;
		Cursor.m_pColorSamplerContext = &m_Paint;
		Cursor.m_ColorSamplerColumns = Grid[0];
		Cursor.m_ColorSamplerRows = Grid[1];
	}

	~CQmChatGradientPaint()
	{
		m_Cursor.m_pfnColorSampler = m_pfnPreviousSampler;
		m_Cursor.m_pColorSamplerContext = m_pPreviousContext;
		m_Cursor.m_ColorSamplerColumns = m_PreviousColumns;
		m_Cursor.m_ColorSamplerRows = m_PreviousRows;
	}

	CQmChatGradientPaint(const CQmChatGradientPaint &) = delete;
	CQmChatGradientPaint &operator=(const CQmChatGradientPaint &) = delete;
};

#endif
