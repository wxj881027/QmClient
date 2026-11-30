#include "hud_map_progress.h"

#include <base/str.h>

#include <engine/graphics.h>
#include <engine/textrender.h>

#include <game/localization.h>

namespace QmHudMapProgress
{
	float MeasureMinimumWidth(ITextRender &TextRender, float Scale, const char *pMapName)
	{
		const float FontSize = 4.4f * Scale;
		const float LabelWidth = TextRender.TextWidth(FontSize, ResolveStripLabel(pMapName, Localize("Map")));
		return MinimumWidth(ClampedMinimumLabelWidth(LabelWidth, Scale), TextRender.TextWidth(FontSize, "100.0%"), Scale);
	}

	void RenderIslandStrip(IGraphics &Graphics, ITextRender &TextRender, const CUIRect &Row, float Scale, bool HasProgress, float Progress, const ColorRGBA &FillColor, float Alpha, const char *pMapName)
	{
		if(Alpha <= 0.01f)
			return;
		const float FontSize = 4.4f * Scale;
		const char *pLabel = ResolveStripLabel(pMapName, Localize("Map"));
		// 百分比始终预留满进度的宽度，数字位数变化不推动横条。
		const float ReservedValueWidth = TextRender.TextWidth(FontSize, "100.0%");
		const float LabelWidth = EffectiveStripLabelWidth(Row.w, TextRender.TextWidth(FontSize, pLabel), ReservedValueWidth, Scale);
		const SStripLayout Layout = StripLayout(Row, LabelWidth, ReservedValueWidth, Scale);
		if(!Layout.m_Visible)
			return;
		Graphics.DrawRect(Layout.m_Track.x, Layout.m_Track.y, Layout.m_Track.w, Layout.m_Track.h, ui_token::color::NEUTRAL_WHITE.WithAlpha(0.18f * Alpha), IGraphics::CORNER_ALL, Layout.m_Track.h * 0.5f);
		if(HasProgress && Progress > 0.0f)
		{
			CUIRect Fill = Layout.m_Track;
			Fill.w *= std::clamp(Progress, 0.0f, 1.0f);
			Graphics.DrawRect(Fill.x, Fill.y, Fill.w, Fill.h, FillColor.WithAlpha(0.95f * Alpha), IGraphics::CORNER_ALL, std::min(Fill.h, Fill.w) * 0.5f);
		}
		char aValue[16];
		if(HasProgress)
			str_format(aValue, sizeof(aValue), "%.1f%%", std::clamp(Progress, 0.0f, 1.0f) * 100.0f);
		else
			str_copy(aValue, "--");
		const ColorRGBA PreviousColor = TextRender.GetTextColor();
		TextRender.TextColor(0.78f, 0.82f, 0.88f, Alpha);
		CTextCursor Cursor;
		Cursor.m_FontSize = FontSize;
		Cursor.m_LineWidth = Layout.m_Label.w + 0.5f;
		Cursor.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_ELLIPSIS_AT_END | TEXTFLAG_DISALLOW_NEWLINE;
		Cursor.SetPosition(vec2(Layout.m_Label.x, Layout.m_Label.y));
		TextRender.TextEx(&Cursor, pLabel);
		TextRender.TextColor(0.95f, 0.97f, 1.0f, Alpha);
		const float ValueWidth = TextRender.TextWidth(FontSize, aValue);
		TextRender.Text(Layout.m_Value.x + Layout.m_Value.w - ValueWidth, Layout.m_Value.y, FontSize, aValue);
		TextRender.TextColor(PreviousColor);
	}
}
