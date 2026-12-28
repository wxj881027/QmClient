#ifndef ENGINE_CLIENT_TEXT_WORD_CURSOR_H
#define ENGINE_CLIENT_TEXT_WORD_CURSOR_H

#include "text_layout_string.h"

#include <engine/textrender.h>

#include <algorithm>
#include <array>
#include <vector>

// 测量和绘制都只记录排版会写回的字段。输入的字号、行宽、装饰及取色上下文由调用方持有。
struct STextLayoutCursorResult
{
	vec2 m_End{};
	float m_LongestLineWidth;
	float m_AlignedFontSize;
	float m_AlignedLineSpacing;
	float m_MaxCharacterHeight;
	float m_VisualLeft, m_VisualRight, m_VisualTop, m_VisualBottom;
	int m_LineCount;
	int m_CharCount;
	int m_GlyphCount;
	int m_Flags;
	bool m_HasVisualBoundingBox;
	bool m_Truncated;

	void Store(const CTextCursor &Cursor)
	{
		m_End = {Cursor.m_X, Cursor.m_Y};
		m_LongestLineWidth = Cursor.m_LongestLineWidth;
		m_AlignedFontSize = Cursor.m_AlignedFontSize;
		m_AlignedLineSpacing = Cursor.m_AlignedLineSpacing;
		m_MaxCharacterHeight = Cursor.m_MaxCharacterHeight;
		m_VisualLeft = Cursor.m_VisualLeft;
		m_VisualRight = Cursor.m_VisualRight;
		m_VisualTop = Cursor.m_VisualTop;
		m_VisualBottom = Cursor.m_VisualBottom;
		m_LineCount = Cursor.m_LineCount;
		m_CharCount = Cursor.m_CharCount;
		m_GlyphCount = Cursor.m_GlyphCount;
		m_Flags = Cursor.m_Flags;
		m_HasVisualBoundingBox = Cursor.m_HasVisualBoundingBox;
		m_Truncated = Cursor.m_Truncated;
	}

	void Apply(CTextCursor &Cursor) const
	{
		Cursor.m_X = m_End.x;
		Cursor.m_Y = m_End.y;
		Cursor.m_LongestLineWidth = m_LongestLineWidth;
		Cursor.m_AlignedFontSize = m_AlignedFontSize;
		Cursor.m_AlignedLineSpacing = m_AlignedLineSpacing;
		Cursor.m_MaxCharacterHeight = m_MaxCharacterHeight;
		if(m_HasVisualBoundingBox)
		{
			Cursor.m_HasVisualBoundingBox = true;
			Cursor.m_VisualLeft = m_VisualLeft;
			Cursor.m_VisualRight = m_VisualRight;
			Cursor.m_VisualTop = m_VisualTop;
			Cursor.m_VisualBottom = m_VisualBottom;
		}
		Cursor.m_LineCount = m_LineCount;
		Cursor.m_CharCount = m_CharCount;
		Cursor.m_GlyphCount = m_GlyphCount;
		Cursor.m_Flags = m_Flags;
		Cursor.m_Truncated = m_Truncated;
	}
};

struct STextDrawCursorResult
{
	STextLayoutCursorResult m_Layout{};
	std::vector<IGraphics::CQuadItem> m_vSelectionQuads;
	int m_SelectionStart;
	int m_SelectionEnd;
	int m_CursorCharacter;
	vec2 m_CursorRenderedPosition;
	bool m_HasCursorRenderedPosition;
	size_t m_ShiftedSplits;

	void Store(const CTextCursor &Cursor, size_t ColorOption)
	{
		m_Layout.Store(Cursor);
		m_vSelectionQuads = Cursor.m_vSelectionQuads;
		m_SelectionStart = Cursor.m_SelectionStart;
		m_SelectionEnd = Cursor.m_SelectionEnd;
		m_CursorCharacter = Cursor.m_CursorCharacter;
		m_CursorRenderedPosition = Cursor.m_CursorRenderedPosition;
		m_HasCursorRenderedPosition = Cursor.m_HasCursorRenderedPosition;
		// 原排版推进色段时将下一段复制到上一段。最后一段之后没有复制。
		m_ShiftedSplits = Cursor.m_vColorSplits.empty() ? 0 : std::min(ColorOption, Cursor.m_vColorSplits.size() - 1);
	}

	// 调用前已经逐字段确认输入游标命中，包括相同的颜色分段及逐字偏移。
	void Apply(CTextCursor &Cursor) const
	{
		m_Layout.Apply(Cursor);
		Cursor.m_vSelectionQuads = m_vSelectionQuads;
		Cursor.m_SelectionStart = m_SelectionStart;
		Cursor.m_SelectionEnd = m_SelectionEnd;
		Cursor.m_CursorCharacter = m_CursorCharacter;
		Cursor.m_CursorRenderedPosition = m_CursorRenderedPosition;
		Cursor.m_HasCursorRenderedPosition = m_HasCursorRenderedPosition;
		for(size_t i = 0; i < m_ShiftedSplits; ++i)
			Cursor.m_vColorSplits[i] = Cursor.m_vColorSplits[i + 1];
	}
};

// 同一个词可能先测宽、折到下一行、按字切分，再正式排版。短词复用已解码的
// 前缀，长词超出的部分继续流式读取。缓冲只在当前段落的排版调用内生效。
template<typename TGlyph>
class CTextWordBuffer
{
public:
	struct SToken
	{
		int m_Character;
		int m_Bytes;
		const TGlyph *m_pGlyph;
	};

private:
	std::array<SToken, 32> m_aTokens;
	size_t m_Count = 0;
	const char *m_pStart = nullptr;
	const char *m_pEnd = nullptr;
	int m_Length = 0;

public:
	int Begin(const char *pStart, const char *pEnd)
	{
		if(m_pStart != pStart || m_pEnd != pEnd)
		{
			m_pStart = pStart;
			m_pEnd = pEnd;
			m_Count = 0;
			m_Length = QmTextWordLength(pStart, pEnd);
		}
		return m_Length;
	}

	SToken Next(size_t Index, const char *&pCurrent, const char *pEnd)
	{
		if(Index < m_Count)
		{
			const auto &Token = m_aTokens[Index];
			pCurrent += Token.m_Bytes;
			return Token;
		}
		const char *pBegin = pCurrent;
		const int Character = QmTextLayoutDecodeCharacter(pCurrent, pEnd);
		const SToken Token{Character, static_cast<int>(pCurrent - pBegin), nullptr};
		if(Index == m_Count && m_Count < m_aTokens.size())
			m_aTokens[m_Count++] = Token;
		return Token;
	}

	void RememberGlyph(size_t Index, const TGlyph *pGlyph)
	{
		if(Index < m_Count)
			m_aTokens[Index].m_pGlyph = pGlyph;
	}
};

// 换行探测只需要排版参数与字符计数，颜色、顶点偏移和选区不影响词宽。
// 不复制整段文字的三个数组，避免每个词都分配并复制与段落长度成正比的数据。
inline CTextCursor QmTextWordMeasureCursor(const CTextCursor &Source, float X, float Y)
{
	CTextCursor Result;
	Result.m_Flags = (Source.m_Flags & ~TEXTFLAG_RENDER) | TEXTFLAG_DISALLOW_NEWLINE;
	Result.m_LineCount = Source.m_LineCount;
	Result.m_GlyphCount = Source.m_GlyphCount;
	Result.m_CharCount = Source.m_CharCount;
	Result.m_MaxLines = Source.m_MaxLines;
	Result.m_StartX = Source.m_StartX;
	Result.m_StartY = Source.m_StartY;
	Result.m_LineWidth = Source.m_LineWidth;
	Result.m_X = X;
	Result.m_Y = Y;
	Result.m_FontSize = Source.m_FontSize;
	Result.m_LineSpacing = Source.m_LineSpacing;
	// 对齐字号在排版入口重新计算；边界框和交互结果不由词宽探测使用。
	return Result;
}

#endif // ENGINE_CLIENT_TEXT_WORD_CURSOR_H
