#ifndef GAME_CLIENT_QMUI_SETTINGSPARAGRAPH_H
#define GAME_CLIENT_QMUI_SETTINGSPARAGRAPH_H

#include "SettingsContentLayout.h"

#include <game/client/ui.h>

#include <algorithm>

struct SSettingsParagraphState
{
	CUIElement m_Element;
	float m_LineSpacing = -1.0f;
};

inline float SettingsParagraphVerticalPadding(float FontSize)
{
	return FontSize * 0.125f;
}

inline float MeasureSettingsParagraph(ITextRender *pText, const char *pValue, float Width, float FontSize, float LineSpacing)
{
	if(!pText || Width <= 0.0f || FontSize <= 0.0f)
		return 0.0f;
	return pText->TextBoundingBox(FontSize, pValue, -1, Width, LineSpacing).m_H + 2.0f * SettingsParagraphVerticalPadding(FontSize);
}

// 测量与绘制使用相同行距；复用公共文本容器，滚动和换色无需逐帧重新排版。
inline void DrawSettingsParagraph(CUi *pUi, SSettingsParagraphState &State, const CUIRect &Rect, const char *pValue, float FontSize, float LineSpacing)
{
	if(!pUi || Rect.w <= 0.0f || Rect.h <= 0.0f || FontSize <= 0.0f || pUi->DrawingSuppressed())
		return;
	if(!State.m_Element.IsRegistered() && !State.m_Element.TryInit(pUi, 1))
		return;
	auto *pElement = State.m_Element.Rect(0);
	if(State.m_LineSpacing != LineSpacing)
	{
		pUi->TextRender()->DeleteTextContainer(pElement->m_UITextContainer);
		pElement->Reset();
		State.m_LineSpacing = LineSpacing;
	}
	CTextCursor Cursor;
	Cursor.SetPosition(vec2(0, 0));
	Cursor.m_FontSize = FontSize;
	Cursor.m_LineSpacing = std::max(0.0f, LineSpacing);
	Cursor.m_LineWidth = Rect.w;
	SLabelProperties Props;
	Props.m_MaxWidth = Rect.w;
	Props.m_LineSpacing = LineSpacing;
	const CQmCardLabelHintScope LiteralText(pUi, false);
	pUi->DoLabelStreamed(*pElement, &Rect, pValue, FontSize, TEXTALIGN_TL, Props, -1, &Cursor, true);
}

// 声明式卡片从行数据重建测量，必须把行距写入声明。段落只预留垂直余量，换行宽度保持整行。
inline void DrawSettingsParagraphRow(CSettingsContentLayoutFlow &Flow, CUi *pUi, SSettingsParagraphState &State, const char *pId, const char *pText, float FontSize, float LineSpacing, float MinimumHeight)
{
	CUIRect Row;
	const auto Measure = [pUi](const SSettingsContentRowDeclaration &Declaration, float Width) {
		return MeasureSettingsParagraph(pUi ? pUi->TextRender() : nullptr, Declaration.m_Text.c_str(), Width, Declaration.m_FontSize, Declaration.m_TextLineSpacing);
	};
	if(Flow.MeasuredControl(pId, pText, MinimumHeight, FontSize, 0.0f, LineSpacing, SettingsParagraphVerticalPadding(FontSize), Row, Measure, 0.0f) && Flow.Drawing())
		DrawSettingsParagraph(pUi, State, Row, Flow.PublishedText(pId, pText), FontSize, LineSpacing);
}

#endif
