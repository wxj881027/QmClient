#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CONSOLE_SYNTAX_UI_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CONSOLE_SYNTAX_UI_H

#include "console_appearance.h"
#include "console_syntax.h"
#include "console_text.h"

#include <game/client/components/binds.h>
#include <game/localization.h>

#include <string_view>
#include <utility>

namespace QmConsoleSyntaxUi
{
	using namespace QmConsoleSyntax;

	template<int N>
	void FormatBindWarning(char (&aBuffer)[N], const CBindStorage &Binds, CBindSlot Slot, const char *pKey)
	{
		aBuffer[0] = '\0';
		if(Slot.m_Key == KEY_UNKNOWN)
			return;
		const char *pBound = Binds.Get(Slot.m_Key, Slot.m_ModifierMask);
		if(!pBound[0])
			return;

		str_format(aBuffer, N, "%s · %s %s · ", Localize("Warning"), pKey, Localize("occupied"));
		str_append(aBuffer, pBound);
	}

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

	// 保留区间使用原文的 UTF-8 字节位置，显示区间跳过组合串。
	struct SCompositionEdit
	{
		SRange m_Replaced{};
		std::string_view m_Text;

		bool ChangesText() const { return !m_Text.empty() || m_Replaced.m_RawStart != m_Replaced.m_RawEnd; }

		bool Apply(std::string &Display) const
		{
			const auto [Start, End] = m_Replaced;
			if(Start > End || End > Display.size())
				return false;
			if(ChangesText())
				Display.replace(Start, End - Start, m_Text);
			return true;
		}

		template<typename FAppend>
		void ForEachRetainedRange(SRange Range, FAppend &&Append) const
		{
			const auto [Start, End] = Range;
			if(Start >= End)
				return;
			if(!ChangesText())
			{
				Append(Range);
				return;
			}

			const auto [ReplaceStart, ReplaceEnd] = m_Replaced;
			const size_t PrefixEnd = std::min(End, ReplaceStart);
			if(Start < PrefixEnd)
				Append({Start, PrefixEnd});
			const size_t SuffixStart = std::max(Start, ReplaceEnd);
			if(SuffixStart < End)
			{
				const size_t DisplaySuffix = ReplaceStart + m_Text.size();
				Append({DisplaySuffix + (SuffixStart - ReplaceEnd), DisplaySuffix + (End - ReplaceEnd)});
			}
		}
	};

	inline std::vector<SRange> ErrorRanges(const SAnalysis &Analysis, const SCompositionEdit &Composition = {})
	{
		std::vector<SRange> vRanges;
		for(const auto &Diagnostic : Analysis.m_vDiagnostics)
			Composition.ForEachRetainedRange(Diagnostic.m_Range, [&](SRange Range) { vRanges.push_back(Range); });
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

	inline std::vector<STextColorSplit> RemapColorSplits(const std::vector<STextColorSplit> &vDocumentSplits, const SCompositionEdit &Composition)
	{
		std::vector<STextColorSplit> vColors;
		vColors.reserve(vDocumentSplits.size());
		for(const auto &Split : vDocumentSplits)
		{
			if(Split.m_CharIndex < 0 || Split.m_Length <= 0)
				continue;
			const size_t Start = Split.m_CharIndex;
			Composition.ForEachRetainedRange({Start, Start + Split.m_Length}, [&](SRange Range) {
				vColors.emplace_back(static_cast<int>(Range.m_RawStart), static_cast<int>(Range.m_RawEnd - Range.m_RawStart), Split.m_Color, Split.m_ColorEnd);
			});
		}
		return vColors;
	}

	inline bool PrepareInputColors(const char *pText, const SCompositionEdit &Composition,
		const QmConsoleAppearance::SPalette &Palette, std::vector<STextColorSplit> &vColors, const SAnalysis *pAnalysis = nullptr, std::string *pDisplayText = nullptr)
	{
		vColors.clear();
		if(pDisplayText != nullptr)
			pDisplayText->clear();
		try
		{
			std::string DisplayText(pText);
			if(!Composition.Apply(DisplayText))
				return false;
			std::vector<STextColorSplit> vLayers;
			if(!Composition.ChangesText() && pAnalysis)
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
				AppendErrors(ErrorRanges(*pAnalysis, Composition), Palette.m_Error, vLayers);
			QmConsoleText::ComposeColorSplits(DisplayText.c_str(), vLayers, vColors);
			if(pDisplayText != nullptr)
				*pDisplayText = std::move(DisplayText);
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
