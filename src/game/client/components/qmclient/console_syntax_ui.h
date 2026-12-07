#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CONSOLE_SYNTAX_UI_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CONSOLE_SYNTAX_UI_H

#include "console_appearance.h"
#include "console_syntax.h"
#include "console_text.h"

namespace QmConsoleSyntaxUi
{
	using namespace QmConsoleSyntax;

	inline ColorRGBA TokenColor(const SToken &Token, const QmConsoleAppearance::SPalette &Palette)
	{
		using namespace QmConsoleAppearance;
		if(Token.m_NestingDepth > 0)
			return Palette.NestingColor(Token.m_NestingDepth);
		switch(Token.m_Kind)
		{
		case EToken::COMMAND: return Palette.m_aColors[COMMAND];
		case EToken::STRING: return Palette.m_aColors[STRING];
		case EToken::NUMBER: return Palette.m_aColors[NUMBER];
		case EToken::COMMENT:
		case EToken::SEPARATOR: return Palette.m_MutedText;
		default: return Palette.m_aColors[PARAMETER];
		}
	}

	inline void AppendColors(const char *pText, const QmConsoleAppearance::SPalette &Palette, std::vector<STextColorSplit> &vColors, int Offset = 0)
	{
		for(const auto &Token : Analyze(pText, std::nullopt, {}, EDomain::LOCAL, false).m_vTokens)
		{
			const auto [Start, End] = Token.m_Range;
			vColors.emplace_back(Offset + static_cast<int>(Start), static_cast<int>(End - Start), TokenColor(Token, Palette));
		}
	}

	inline std::vector<SRange> ErrorRanges(const SAnalysis &Analysis, size_t CompositionAt = 0, size_t CompositionLength = 0)
	{
		std::vector<SRange> vRanges;
		for(const auto &Diagnostic : Analysis.m_vDiagnostics)
		{
			const auto [Start, End] = Diagnostic.m_Range;
			if(Start >= End)
				continue;
			if(CompositionLength == 0 || End <= CompositionAt)
				vRanges.push_back({Start, End});
			else if(Start >= CompositionAt)
				vRanges.push_back({Start + CompositionLength, End + CompositionLength});
			else
			{
				vRanges.push_back({Start, CompositionAt});
				vRanges.push_back({CompositionAt + CompositionLength, End + CompositionLength});
			}
		}
		std::sort(vRanges.begin(), vRanges.end(), [](const auto &A, const auto &B) { return A.m_RawStart < B.m_RawStart; });
		size_t Count = 0;
		for(const auto Range : vRanges)
		{
			if(Count > 0 && Range.m_RawStart <= vRanges[Count - 1].m_RawEnd)
				vRanges[Count - 1].m_RawEnd = std::max(vRanges[Count - 1].m_RawEnd, Range.m_RawEnd);
			else
				vRanges[Count++] = Range;
		}
		vRanges.resize(Count);
		return vRanges;
	}

	inline void AppendErrors(const std::vector<SRange> &vRanges, ColorRGBA Error, std::vector<STextColorSplit> &vLayers)
	{
		for(const auto &[Start, End] : vRanges)
			vLayers.emplace_back(static_cast<int>(Start), static_cast<int>(End - Start), Error);
	}

	inline void AppendLineSplits(const std::vector<STextColorSplit> &vLineSplits, size_t LineStart, std::vector<STextColorSplit> &vDocumentSplits)
	{
		for(auto Split : vLineSplits)
		{
			Split.m_CharIndex += static_cast<int>(LineStart);
			vDocumentSplits.push_back(Split);
		}
	}

	inline bool PrepareInputColors(const char *pText, int CursorOffset, const char *pComposition,
		const QmConsoleAppearance::SPalette &Palette, std::vector<STextColorSplit> &vColors, const SAnalysis *pAnalysis = nullptr)
	{
		vColors.clear();
		try
		{
			std::string DisplayText(pText);
			const size_t CompositionLength = pComposition ? str_length(pComposition) : 0;
			if(pComposition)
			{
				if(CursorOffset < 0 || static_cast<size_t>(CursorOffset) > DisplayText.size())
					return false;
				DisplayText.insert(CursorOffset, pComposition);
			}
			std::vector<STextColorSplit> vLayers;
			if(CompositionLength == 0 && pAnalysis)
			{
				for(const auto &Token : pAnalysis->m_vTokens)
				{
					const auto [Start, End] = Token.m_Range;
					vLayers.emplace_back(static_cast<int>(Start), static_cast<int>(End - Start), TokenColor(Token, Palette));
				}
			}
			else
				AppendColors(DisplayText.c_str(), Palette, vLayers);
			if(pAnalysis)
				AppendErrors(ErrorRanges(*pAnalysis, CursorOffset, CompositionLength), Palette.m_Error, vLayers);
			QmConsoleText::ComposeColorSplits(DisplayText.c_str(), vLayers, vColors);
			return true;
		}
		catch(const std::bad_alloc &)
		{
		}
		catch(const std::length_error &)
		{
		}
		vColors.clear();
		return false;
	}
}

#endif
