#include "console_completion.h"

#include <algorithm>
#include <array>
#include <numeric>
#include <stdexcept>
#include <tuple>

namespace QmConsoleSyntax
{
	namespace
	{
		char Lower(char Byte)
		{
			return Byte >= 'A' && Byte <= 'Z' ? Byte + ('a' - 'A') : Byte;
		}

		size_t CommonPrefix(std::string_view A, std::string_view B)
		{
			return std::mismatch(A.begin(), A.end(), B.begin(), B.end(), [](char L, char R) { return Lower(L) == Lower(R); }).first - A.begin();
		}

		bool MatchesWords(std::string_view Value, std::string_view Prefix)
		{
			while(true)
			{
				const size_t Separator = Prefix.find('_');
				if(!StartsWith(Value, Prefix.substr(0, Separator)))
					return false;
				if(Separator == std::string_view::npos)
					return true;
				const size_t Boundary = Value.find('_');
				if(Boundary == std::string_view::npos)
					return false;
				Value.remove_prefix(Boundary + 1);
				Prefix.remove_prefix(Separator + 1);
			}
		}

		int MatchRank(std::string_view Value, std::string_view Prefix)
		{
			if(Equal(Value, Prefix))
				return 0;
			if(StartsWith(Value, Prefix))
				return 1;
			int Rank = 4;
			for(size_t At = 0; At + Prefix.size() <= Value.size(); ++At)
			{
				const bool Boundary = At == 0 || Value[At - 1] == '_' || Value[At - 1] == '-' || Value[At - 1] == '/';
				if(Boundary && MatchesWords(Value.substr(At), Prefix))
					return 2;
				if(StartsWith(Value.substr(At), Prefix))
					Rank = 3;
			}
			return Rank;
		}

		bool LessNoCase(std::string_view A, std::string_view B)
		{
			return std::lexicographical_compare(A.begin(), A.end(), B.begin(), B.end(), [](char L, char R) { return Lower(L) < Lower(R); });
		}

		constexpr std::array<std::string_view, 4> MODIFIERS{"ctrl", "shift", "alt", "gui"};

		void KeyCandidates(std::string_view Prefix, const SSources &Sources, std::vector<std::string> &vCandidates)
		{
			const auto LastPlus = Prefix.rfind('+');
			const size_t MainKey = LastPlus == std::string_view::npos ? 0 : LastPlus + 1;
			const auto Modifiers = Prefix.substr(0, MainKey);
			auto Remaining = Modifiers;
			while(!Remaining.empty())
			{
				const size_t Plus = Remaining.find('+');
				const auto Name = Remaining.substr(0, Plus);
				if(std::none_of(MODIFIERS.begin(), MODIFIERS.end(), [Name](auto Modifier) { return Equal(Name, Modifier); }))
					return;
				Remaining.remove_prefix(Plus + 1);
			}
			for(auto Modifier : MODIFIERS)
			{
				if(StartsWith(Modifier, Prefix.substr(MainKey)))
					vCandidates.emplace_back(std::string(Modifiers) + std::string(Modifier) + "+");
			}
			std::vector<std::string> vKeys;
			if(Sources.m_List)
				Sources.m_List(EDomain::LOCAL, ESource::KEY, vKeys);
			for(auto &Key : vKeys)
			{
				if(Equal(Key, "escape") || MatchRank(Key, Prefix.substr(MainKey)) == 4)
					continue;
				vCandidates.emplace_back(std::string(Modifiers) + Key);
			}
		}

		std::string Escape(std::string_view Value)
		{
			std::string Result;
			for(char Byte : Value)
			{
				if(Byte == '"' || Byte == '\\')
					Result.push_back('\\');
				Result.push_back(Byte);
			}
			return Result;
		}

		std::string Encode(std::string_view Value, const SCompletion &Completion, bool AppendSpace)
		{
			std::string Result(Value);
			if(Completion.m_Quoted)
				Result = Escape(Result);
			else if(Completion.m_Role != ERole::COMMAND && Value.find_first_of(" \t\r\n;#\"\\") != std::string_view::npos)
				Result = '"' + Escape(Result) + '"';
			if(AppendSpace)
				Result.push_back(' ');
			for(int Depth = 0; Depth < Completion.m_OuterQuotes; ++Depth)
				Result = Escape(Result);
			return Result;
		}

		bool NeedsSpace(std::string_view Candidate, const SCompletion &Completion, const SSources &Sources)
		{
			if(Completion.m_Source == ESource::KEY)
				return Completion.m_KeyNeedsCommand && !Candidate.ends_with('+');
			if(Completion.m_Role == ERole::COMMAND && Sources.m_FindCommand)
			{
				const auto Command = Sources.m_FindCommand(Completion.m_Domain, Candidate);
				return Command && !Command->m_Params.empty();
			}
			return false;
		}
	} // namespace

	bool Equal(std::string_view Left, std::string_view Right)
	{
		return Left.size() == Right.size() && StartsWith(Left, Right);
	}

	bool StartsWith(std::string_view Text, std::string_view Prefix)
	{
		return CommonPrefix(Text, Prefix) == Prefix.size();
	}

	void RankCandidates(std::vector<std::string> &vCandidates, std::string_view Prefix)
	{
		std::vector<std::pair<int, std::string>> vRanked;
		for(auto &Candidate : vCandidates)
		{
			const int Rank = MatchRank(Candidate, Prefix);
			if(Rank < 4)
				vRanked.emplace_back(Rank, std::move(Candidate));
		}
		std::sort(vRanked.begin(), vRanked.end(), [](const auto &A, const auto &B) {
			const auto Left = std::tuple(A.first, A.second.size());
			const auto Right = std::tuple(B.first, B.second.size());
			return Left == Right ? LessNoCase(A.second, B.second) : Left < Right;
		});
		vCandidates.clear();
		for(auto &[Rank, Candidate] : vRanked)
		{
			if(vCandidates.empty() || !Equal(vCandidates.back(), Candidate))
				vCandidates.push_back(std::move(Candidate));
		}
	}

	std::string SuggestCommand(std::string_view Name, const std::vector<std::string> &vCommands)
	{
		std::string Result;
		size_t BestDistance = 3;
		size_t BestPrefix = 0;
		std::vector<size_t> vPrevious(Name.size() + 1);
		std::vector<size_t> vCurrent(Name.size() + 1);
		for(const auto &Command : vCommands)
		{
			if(Command.size() + 2 < Name.size() || Name.size() + 2 < Command.size())
				continue;
			std::iota(vPrevious.begin(), vPrevious.end(), 0);
			for(size_t Row = 1; Row <= Command.size(); ++Row)
			{
				vCurrent[0] = Row;
				for(size_t Col = 1; Col <= Name.size(); ++Col)
					vCurrent[Col] = std::min({vCurrent[Col - 1] + 1, vPrevious[Col] + 1, vPrevious[Col - 1] + (Lower(Command[Row - 1]) != Lower(Name[Col - 1]))});
				vCurrent.swap(vPrevious);
			}
			const size_t Distance = vPrevious.back();
			const size_t Prefix = CommonPrefix(Name, Command);
			if(Distance <= 2 && (Distance < BestDistance ||
						    (Distance == BestDistance && (Prefix > BestPrefix || (Prefix == BestPrefix && LessNoCase(Command, Result))))))
			{
				Result = Command;
				BestDistance = Distance;
				BestPrefix = Prefix;
			}
		}
		return Result;
	}

	void CollectCandidates(SCompletion &Completion, const SSources &Sources, std::vector<std::string> vLiterals)
	{
		if(Completion.m_Source == ESource::NONE || (Completion.m_Domain == EDomain::REMOTE && !Sources.m_RemoteReady))
			return;
		auto &vCandidates = Completion.m_vCandidates;
		if(Completion.m_Source == ESource::KEY)
		{
			KeyCandidates(Completion.m_Prefix, Sources, vCandidates);
			// 修饰键之前的部分固定，匹配等级按正在输入的主键或下一段修饰键计算。
			const size_t LastPlus = Completion.m_Prefix.rfind('+');
			const size_t MainKey = LastPlus == std::string::npos ? 0 : LastPlus + 1;
			std::string Modifiers = Completion.m_Prefix.substr(0, MainKey);
			std::transform(Modifiers.begin(), Modifiers.end(), Modifiers.begin(), Lower);
			for(auto &Candidate : vCandidates)
				Candidate.erase(0, MainKey);
			RankCandidates(vCandidates, std::string_view(Completion.m_Prefix).substr(MainKey));
			for(auto &Candidate : vCandidates)
				Candidate.insert(0, Modifiers);
			return;
		}
		if(Completion.m_Source == ESource::LITERAL)
			vCandidates = std::move(vLiterals);
		else if(Sources.m_List)
			Sources.m_List(Completion.m_Domain, Completion.m_Source, vCandidates);
		RankCandidates(vCandidates, Completion.m_Prefix);
	}

	std::optional<SEdit> ApplyCompletion(std::string_view Text, const SCompletion &Completion,
		std::string_view Candidate, const SSources &Sources, size_t Capacity, bool Final)
	try
	{
		const auto [Start, End] = Completion.m_Replace;
		if(Start > End || End > Text.size())
			return std::nullopt;
		const bool CanAppend = End == Text.size() || std::string_view(" \r\n\t\"\\").find(Text[End]) == std::string_view::npos;
		const std::string Replacement = Encode(Candidate, Completion, Final && CanAppend && NeedsSpace(Candidate, Completion, Sources));
		if(Text.size() - (End - Start) + Replacement.size() >= Capacity)
			return std::nullopt;
		SEdit Edit{std::string(Text), Start + Replacement.size()};
		Edit.m_Text.replace(Start, End - Start, Replacement);
		return Edit;
	}
	catch(const std::bad_alloc &)
	{
		return std::nullopt;
	}
	catch(const std::length_error &)
	{
		return std::nullopt;
	}

	void CCompletionCycle::Reset()
	{
		m_Original.reset();
		m_Selected = -1;
		m_AppliedPrefix = false;
	}

	std::optional<SEdit> CCompletionCycle::Tab(std::string_view Text, const SCompletion &Completion,
		const SSources &Sources, size_t Capacity, bool Reverse)
	try
	{
		const auto &Context = Current(Completion);
		const auto &vCandidates = Context.m_vCandidates;
		if(vCandidates.empty())
			return std::nullopt;
		const int Count = static_cast<int>(vCandidates.size());
		if(Count == 1)
			return ApplyCompletion(Text, Context, vCandidates.front(), Sources, Capacity);
		int Next = m_Selected == -1 ? (Reverse ? Count - 1 : 0) : (m_Selected + (Reverse ? Count - 1 : 1)) % Count;
		std::string_view Value = vCandidates[Next];
		if(!m_AppliedPrefix && m_Selected == -1 && !Reverse)
		{
			size_t Length = vCandidates.front().size();
			for(const auto &Candidate : vCandidates)
				Length = std::min(Length, CommonPrefix(vCandidates.front(), Candidate));
			// 公共前缀可能停在一个 UTF-8 字符中间。
			while(Length < vCandidates.front().size() && (static_cast<unsigned char>(vCandidates.front()[Length]) & 0xc0) == 0x80)
				--Length;
			if(Length > Context.m_Prefix.size())
			{
				Value = std::string_view(vCandidates.front()).substr(0, Length);
				Next = -1;
			}
		}
		auto Edit = ApplyCompletion(Text, Context, Value, Sources, Capacity, false);
		if(Edit)
		{
			if(!m_Original)
				m_Original = Context;
			m_Original->m_Replace.m_RawEnd = Edit->m_Cursor;
			m_Selected = Next;
			m_AppliedPrefix = Next == -1;
		}
		return Edit;
	}
	catch(const std::bad_alloc &)
	{
		return std::nullopt;
	}
	catch(const std::length_error &)
	{
		return std::nullopt;
	}

	std::string GhostText(std::string_view Text, size_t Cursor, const SCompletion &Completion, const SGhostInput &Input)
	{
		if(Input.m_Searching || Input.m_Hidden || Input.m_HasSelection || Input.m_Composing || Input.m_Cycling ||
			Text.empty() || Cursor != Text.size() || Completion.m_Replace.m_RawEnd != Cursor ||
			Completion.m_Replace.m_RawStart > Cursor ||
			Completion.m_Prefix.empty() || Completion.m_vCandidates.empty())
			return {};
		const auto &Candidate = Completion.m_vCandidates.front();
		if(Candidate.size() <= Completion.m_Prefix.size() || !StartsWith(Candidate, Completion.m_Prefix))
			return {};
		const std::string Encoded = Encode(Candidate, Completion, false);
		const auto RawPrefix = Text.substr(Completion.m_Replace.m_RawStart);
		if(StartsWith(Encoded, RawPrefix))
			return Encoded.substr(RawPrefix.size());
		// 裸写路径需要整段加引号时，行内预览仍接续玩家已经输入的路径。
		return Candidate.substr(Completion.m_Prefix.size());
	}

	std::optional<SEdit> AcceptGhost(std::string_view Text, size_t Cursor, const SCompletion &Completion,
		const SGhostInput &Input, const SSources &Sources, size_t Capacity)
	{
		if(GhostText(Text, Cursor, Completion, Input).empty())
			return std::nullopt;
		return ApplyCompletion(Text, Completion, Completion.m_vCandidates.front(), Sources, Capacity);
	}
} // namespace QmConsoleSyntax
