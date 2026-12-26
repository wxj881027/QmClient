#include "console_syntax.h"

#include "console_completion.h"

#include <base/str.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace QmConsoleSyntax
{
	namespace
	{
		constexpr int MAX_DEPTH = 6;
		constexpr std::array<std::string_view, 9> COLORS{"red", "yellow", "green", "cyan", "blue", "magenta", "white", "gray", "black"};

		struct SLayer
		{
			std::string_view m_Text;
			size_t m_RawOffset = 0;
			// 已解转义字节的边界映回整行。裸写的子命令可直接沿用父层边界。
			const size_t *m_pRawBoundaries = nullptr;
			int m_Depth = 0;
			int m_QuoteDepth = 0;

			size_t Raw(size_t Index) const { return m_pRawBoundaries ? m_pRawBoundaries[Index] : m_RawOffset + Index; }
			SRange Range(size_t Start, size_t End) const { return {Raw(Start), Raw(End)}; }
		};

		struct SArgument
		{
			size_t m_Start;
			size_t m_End;
			std::string m_Value;
			std::vector<size_t> m_vBoundaries;
			bool m_Quoted = false;
			bool m_Closed = false;
		};

		struct SParam
		{
			char m_Type;
			bool m_Optional;
			std::string_view m_Label;
			std::vector<std::string> m_vLiterals;
		};

		std::vector<SParam> Params(std::string_view Format)
		{
			std::vector<SParam> vParams;
			bool Optional = false;
			while(!Format.empty())
			{
				const char Type = Format.front();
				Format.remove_prefix(1);
				if(Type == '?')
				{
					Optional = true;
					continue;
				}
				SParam Param{Type, Optional, {}, {}};
				if(Format.starts_with('['))
				{
					const size_t Close = Format.find(']');
					if(Close == std::string_view::npos)
						break;
					Param.m_Label = Format.substr(1, Close - 1);
					Format.remove_prefix(Close + 1);
					if(Format.starts_with(' '))
						Format.remove_prefix(1);
					auto LiteralList = Param.m_Label;
					while(LiteralList.starts_with('\''))
					{
						const size_t End = LiteralList.find('\'', 1);
						if(End == std::string_view::npos)
							break;
						Param.m_vLiterals.emplace_back(LiteralList.substr(1, End - 1));
						LiteralList.remove_prefix(End + 1);
						while(!LiteralList.empty() && str_isspace(LiteralList.front()))
							LiteralList.remove_prefix(1);
						if(!LiteralList.starts_with('|'))
							break;
						LiteralList.remove_prefix(1);
						while(!LiteralList.empty() && str_isspace(LiteralList.front()))
							LiteralList.remove_prefix(1);
					}
				}
				vParams.push_back(std::move(Param));
			}
			return vParams;
		}

		bool Escaped(std::string_view Text, size_t At, size_t End)
		{
			return Text[At] == '\\' && At + 1 < End && (Text[At + 1] == '\\' || Text[At + 1] == '"');
		}

		SArgument ReadArgument(const SLayer &Layer, size_t Start, size_t End, bool Rest)
		{
			SArgument Arg{Start, Start, {}, {}};
			const auto Text = Layer.m_Text;
			size_t At = Start;
			if(Text[At] == '"')
			{
				Arg.m_Quoted = true;
				Arg.m_vBoundaries.push_back(Layer.Raw(++At));
				while(At < End && Text[At] != '"')
				{
					if(Escaped(Text, At, End))
						++At;
					Arg.m_Value.push_back(Text[At++]);
					Arg.m_vBoundaries.push_back(Layer.Raw(At));
				}
				Arg.m_Closed = At < End;
				Arg.m_End = At + Arg.m_Closed;
			}
			else
			{
				if(Rest)
					At = End;
				else
					while(At < End && !str_isspace(Text[At]))
						++At;
				Arg.m_End = At;
				Arg.m_Value = Text.substr(Start, At - Start);
			}
			return Arg;
		}

		int NestedArgument(std::string_view Command)
		{
			if(Command == "bind" || Command == "add_bindwheel" || Command == "remove_bindwheel")
				return 1;
			if(Command == "bindwheel")
				return 2;
			return Command == "rcon" ? 0 : -1;
		}

		bool IsToggle(std::string_view Command)
		{
			return Command == "toggle" || Command == "+toggle" || Command == "+toggle_restore";
		}

		ESource ArgumentSource(std::string_view Command, int Index)
		{
			if(Index == 0)
			{
				if(Command == "bind" || Command == "binds" || Command == "unbind")
					return ESource::KEY;
				if(IsToggle(Command) || Command == "reset" || Command == "echo_config")
					return ESource::SETTING;
				if(Command == "exec" || Command == "+toggle_exec")
					return ESource::CFG_FILE;
				if(Command == "sv_map" || Command == "change_map")
					return ESource::MAP;
				if(Command == "tune" || Command == "tune_reset" || Command == "toggle_tune")
					return ESource::TUNE;
				if(Command == "access_level")
					return ESource::COMMAND;
			}
			if(Index == 1 && Command == "+toggle_exec")
				return ESource::CFG_FILE;
			if(Index == 1 && Command == "tune_zone")
				return ESource::TUNE;
			return ESource::NONE;
		}

		std::string_view StructuralParams(std::string_view Command)
		{
			if(Command == "bind")
				return "s[key] ?r[command]";
			if(Command == "binds")
				return "?s[key]";
			if(Command == "unbind")
				return "s[key]";
			if(Command == "rcon")
				return "r[rcon-command]";
			if(Command == "exec")
				return "r[file]";
			if(Command == "bindwheel")
				return "i[index] s[name] s[command]";
			if(Command == "add_bindwheel" || Command == "remove_bindwheel")
				return "s[name] s[command]";
			return {};
		}

		std::string LowerName(std::string_view Name)
		{
			std::string Result(Name);
			for(char &Byte : Result)
				if(Byte >= 'A' && Byte <= 'Z')
					Byte += 'a' - 'A';
			return Result;
		}

		bool Integer(const std::string &Value, int &Number)
		{
			return str_toint(Value.c_str(), &Number) && Number != std::numeric_limits<int>::min() && Number != std::numeric_limits<int>::max();
		}

		bool ValidColor(const std::string &Value)
		{
			if(std::any_of(COLORS.begin(), COLORS.end(), [&](auto Color) { return Equal(Value, Color); }))
				return true;
			if(Value.starts_with('$'))
			{
				return (Value.size() == 7 || Value.size() == 9) &&
				       Value.find_first_not_of("0123456789abcdefABCDEF", 1) == std::string::npos;
			}
			const size_t Start = Value.starts_with('-') || Value.starts_with('+') ? 1 : 0;
			return Value.size() > Start && Value.find_first_not_of("0123456789", Start) == std::string::npos &&
			       str_toulong_base(Value.c_str(), 10) != std::numeric_limits<unsigned long>::max();
		}

		std::optional<EIssue> CheckValue(const std::string &Value, const SParam &Param, SConfig Config, int MaxClients)
		{
			if(!Param.m_vLiterals.empty() && std::none_of(Param.m_vLiterals.begin(), Param.m_vLiterals.end(), [&](const auto &Literal) { return Equal(Value, Literal); }))
				return EIssue::INVALID_LITERAL;
			if(Param.m_Type == 'i' || Config.m_Type == EConfig::INT)
			{
				int Number;
				if(!Integer(Value, Number))
					return EIssue::INVALID_INTEGER;
				// 与整型变量赋值一致：相同端点表示不夹紧，max=0 表示没有上界。
				if(Config.m_Type == EConfig::INT && Config.m_Min != Config.m_Max &&
					(Number < Config.m_Min || (Config.m_Max != 0 && Number > Config.m_Max)))
					return EIssue::OUT_OF_RANGE;
			}
			if(Param.m_Type == 'f')
			{
				float Float;
				if(!str_tofloat(Value.c_str(), &Float) || !std::isfinite(Float) ||
					Float == std::numeric_limits<float>::max() || Float == std::numeric_limits<float>::min())
					return EIssue::INVALID_FLOAT;
			}
			if((Param.m_Type == 'c' || Config.m_Type == EConfig::COLOR) && !ValidColor(Value))
				return EIssue::INVALID_COLOR;
			if(Param.m_Type == 'v' && Value != "me" && Value != "all")
			{
				int Number;
				if(!Integer(Value, Number) || Number < 0 || Number >= MaxClients)
					return EIssue::INVALID_VICTIM;
			}
			return std::nullopt;
		}

		class CAnalyzer
		{
			const SSources &m_Sources;
			const std::optional<size_t> m_Cursor;
			const bool m_CheckSemantics;
			std::array<std::optional<std::vector<std::string>>, 2> m_aCommands;

			bool At(SRange Range) const { return m_Cursor && *m_Cursor >= Range.m_RawStart && *m_Cursor <= Range.m_RawEnd; }

			void Token(const SLayer &Layer, size_t Start, size_t End, EToken Kind, std::string Value, bool ExecPath = false, bool OpensNesting = false)
			{
				m_Result.m_vTokens.push_back({Layer.Range(Start, End), std::move(Value), Kind, Layer.m_QuoteDepth, Layer.m_Depth + OpensNesting, ExecPath});
			}

			void Diagnose(EIssue Issue, SRange Range, std::string_view Value = {}, std::string Suggestion = {})
			{
				m_Result.m_vDiagnostics.push_back({Range, Issue, std::string(Value), std::move(Suggestion)});
			}

			std::optional<SCommand> Lookup(EDomain Domain, std::string_view Name) const
			{
				return m_Sources.m_FindCommand && (Domain == EDomain::LOCAL || m_Sources.m_RemoteReady) ?
					       m_Sources.m_FindCommand(Domain, Name) :
					       std::nullopt;
			}

			std::string Suggest(EDomain Domain, std::string_view Name)
			{
				auto &Commands = m_aCommands[static_cast<size_t>(Domain)];
				if(!Commands)
				{
					Commands.emplace();
					if(m_Sources.m_List)
						m_Sources.m_List(Domain, ESource::COMMAND, *Commands);
				}
				return SuggestCommand(Name, *Commands);
			}

			bool Complete(const SLayer &Layer, EDomain Domain, SRange Range, std::string_view Value,
				std::string_view Command, int Index, ESource Source, bool Quoted, std::vector<std::string> vLiterals = {}, bool FreeText = false)
			{
				if(!At(Range))
					return false;
				auto &Context = m_Result.m_Completion;
				Context = {};
				Context.m_Replace = Range;
				Context.m_Prefix = Value;
				Context.m_Command = Command;
				Context.m_Domain = Domain;
				Context.m_Source = Source;
				// 引号内自由文本把命令候选映射回 COMMAND，补全后才会按命令参数规则追加空格。
				const bool QuotedCommand = FreeText && Quoted && Source == ESource::COMMAND;
				Context.m_Role = Index == -1 || QuotedCommand ? ERole::COMMAND : FreeText ? ERole::FREE_TEXT :
													    ERole::ARGUMENT;
				Context.m_Argument = Index;
				Context.m_OuterQuotes = Layer.m_QuoteDepth;
				Context.m_Quoted = Quoted;
				Context.m_KeyNeedsCommand = Equal(Command, "bind");
				CollectCandidates(Context, m_Sources, std::move(vLiterals));
				return !Context.m_vCandidates.empty();
			}

			bool Argument(const SLayer &Layer, EDomain Domain, const SArgument &Arg, std::string_view Command,
				int Index, const SParam &Param, SConfig Config, bool Semantic)
			{
				const size_t Start = Arg.m_Start + Arg.m_Quoted;
				const size_t End = Arg.m_End - Arg.m_Closed;
				const auto Range = Layer.Range(Start, End);
				const bool Nested = Index == NestedArgument(Command);
				const bool Remote = Command == "rcon";
				auto Source = ArgumentSource(Command, Index);
				auto vLiterals = Param.m_vLiterals;
				if(vLiterals.empty() && (Param.m_Type == 'c' || Config.m_Type == EConfig::COLOR))
					vLiterals.assign(COLORS.begin(), COLORS.end());
				if(vLiterals.empty() && Config.m_Type == EConfig::INT && Config.m_Min == 0 && Config.m_Max == 1)
					vLiterals = {"0", "1"};
				if(!vLiterals.empty())
					Source = ESource::LITERAL;
				const bool FreeText = Source == ESource::NONE &&
						      (Param.m_Type == 'r' || Command == "say" || Command == "say_team" || Command == "echo" || Command == "chat");

				EToken Kind = EToken::PARAMETER;
				if(Arg.m_Quoted)
					Kind = EToken::STRING;
				else if(Source == ESource::KEY)
					Kind = EToken::KEY;
				else if(Source == ESource::CFG_FILE || LowerName(Arg.m_Value).ends_with(".cfg"))
					Kind = EToken::PATH;
				else if(IsNumber(Arg.m_Value))
					Kind = EToken::NUMBER;
				Token(Layer, Arg.m_Start, Arg.m_End, Kind, Arg.m_Value, Command == "exec" && Index == 0 && Domain == EDomain::LOCAL, Nested);

				if(Nested)
				{
					if(Layer.m_Depth >= MAX_DEPTH)
					{
						if(m_CheckSemantics)
							Diagnose(EIssue::TOO_MANY_NESTING, Range);
						return false;
					}
					const SLayer Child{Arg.m_Value, Range.m_RawStart,
						Arg.m_Quoted ? Arg.m_vBoundaries.data() : Layer.m_pRawBoundaries ? Layer.m_pRawBoundaries + Start :
														   nullptr,
						Layer.m_Depth + 1, Layer.m_QuoteDepth + Arg.m_Quoted};
					Parse(Child, Remote ? EDomain::REMOTE : Domain);
					return false;
				}

				bool Editing = false;
				if(At(Range))
				{
					size_t PrefixLength;
					if(Arg.m_Quoted)
						PrefixLength = std::upper_bound(Arg.m_vBoundaries.begin(), Arg.m_vBoundaries.end(), *m_Cursor) - Arg.m_vBoundaries.begin() - 1;
					else if(Layer.m_pRawBoundaries)
						PrefixLength = std::upper_bound(Layer.m_pRawBoundaries + Start, Layer.m_pRawBoundaries + End + 1, *m_Cursor) - (Layer.m_pRawBoundaries + Start) - 1;
					else
						PrefixLength = *m_Cursor - Range.m_RawStart;
					const ESource CompletionSource = FreeText && Arg.m_Quoted ? ESource::COMMAND : Source;
					Editing = Complete(Layer, Domain, Range, std::string_view(Arg.m_Value).substr(0, PrefixLength), Command, Index, CompletionSource, Arg.m_Quoted,
						std::move(vLiterals), FreeText);
				}
				if(!Semantic || Editing)
					return Editing;
				const auto ErrorRange = Range.m_RawEnd != Range.m_RawStart ? Range : Layer.Range(Arg.m_Start, Arg.m_End);
				if(Source == ESource::KEY && (Arg.m_Value.empty() || (m_Sources.m_IsValidKey && !m_Sources.m_IsValidKey(Arg.m_Value))))
					Diagnose(EIssue::INVALID_KEY, ErrorRange, Arg.m_Value);
				else if(Source == ESource::SETTING && m_Sources.m_FindConfig && m_Sources.m_FindConfig(Domain, Arg.m_Value).m_Type == EConfig::NONE)
					Diagnose(EIssue::UNKNOWN_CONFIG, ErrorRange, Arg.m_Value);
				else if(const auto Issue = CheckValue(Arg.m_Value, Param, Config, m_Sources.m_MaxClients))
					Diagnose(*Issue, ErrorRange, Arg.m_Value);
				return false;
			}

			void Statement(const SLayer &Layer, EDomain Domain, size_t Start, size_t End)
			{
				const auto Text = Layer.m_Text;
				while(Start < End && str_isspace(Text[Start]))
					++Start;
				if(Start == End)
				{
					Complete(Layer, Domain, Layer.Range(Start, Start), {}, {}, -1, ESource::COMMAND, false);
					return;
				}

				size_t At = Start;
				while(At < End && !str_isspace(Text[At]))
					++At;
				const auto Name = Text.substr(Start, At - Start);
				const auto Info = Lookup(Domain, Name);
				const auto Head = LowerName(Info ? std::string_view(Info->m_Name) : Name);
				const auto NameRange = Layer.Range(Start, At);
				Token(Layer, Start, At, EToken::COMMAND, std::string(Name));
				bool Editing = false;
				if(AtCursor(Layer, Start, At))
				{
					size_t PrefixEnd = Start;
					while(PrefixEnd < At && Layer.Raw(PrefixEnd + 1) <= *m_Cursor)
						++PrefixEnd;
					Editing = Complete(Layer, Domain, NameRange, Text.substr(Start, PrefixEnd - Start), Head, -1, ESource::COMMAND, false);
				}
				else if(AtCursor(Layer, At, End))
				{
					m_Result.m_Completion = {};
					m_Result.m_Completion.m_Command = Head;
					m_Result.m_Completion.m_Domain = Domain;
				}
				const bool Semantic = m_CheckSemantics && (Domain == EDomain::LOCAL || m_Sources.m_RemoteReady);
				if(Semantic && m_Sources.m_FindCommand && !Info && !Editing)
					Diagnose(EIssue::UNKNOWN_COMMAND, NameRange, Name, Suggest(Domain, Name));

				const auto vParams = Params(Info ? std::string_view(Info->m_Params) : StructuralParams(Head));
				SConfig TargetConfig;
				bool EditingLastArgument = false;
				for(int Index = 0;; ++Index)
				{
					while(At < End && str_isspace(Text[At]))
						++At;
					const bool HasParam = static_cast<size_t>(Index) < vParams.size();
					const SParam &Param = HasParam ? vParams[Index] : FALLBACK;
					const SConfig Config = Index == 0 && Info ? Info->m_Config : TargetConfig;
					if(At == End)
					{
						if(HasParam && !Param.m_Optional && Semantic && !Editing && !EditingLastArgument)
							Diagnose(EIssue::MISSING_ARGUMENT, NameRange, Param.m_Label.empty() ? std::string_view(&Param.m_Type, 1) : Param.m_Label);
						if(End > Start + Name.size() && str_isspace(Text[End - 1]) && (HasParam || !Info))
						{
							if(Index == NestedArgument(Head))
								Complete(Layer, Head == "rcon" ? EDomain::REMOTE : Domain, Layer.Range(End, End), {}, {}, -1, ESource::COMMAND, false);
							else
							{
								const SArgument Empty{End, End, {}, {}};
								Argument(Layer, Domain, Empty, Head, Index, Param, Config, false);
								m_Result.m_vTokens.pop_back();
							}
						}
						break;
					}
					const bool Rest = Param.m_Type == 'r';
					const auto Arg = ReadArgument(Layer, At, End, Rest);
					if(Index == 0 && Head == "bind" && Domain == EDomain::LOCAL && Layer.m_Depth == 0 &&
						AtCursor(Layer, Start, End) && (!Arg.m_Quoted || Arg.m_Closed))
						m_Result.m_BindKey = Arg.m_Value;
					EditingLastArgument = Argument(Layer, Domain, Arg, Head, Index, Param, Config, Semantic && (HasParam || !Info));
					if(Index == 0 && IsToggle(Head) && m_Sources.m_FindConfig && Semantic)
						TargetConfig = m_Sources.m_FindConfig(Domain, Arg.m_Value);
					At = Arg.m_End;
					if(Rest && !Arg.m_Quoted)
						break;
				}
			}

			bool AtCursor(const SLayer &Layer, size_t Start, size_t End) const { return At(Layer.Range(Start, End)); }
			static constexpr SParam FALLBACK{'s', true, {}, {}};

		public:
			SAnalysis m_Result;

			CAnalyzer(const SSources &Sources, std::optional<size_t> Cursor, bool CheckSemantics) :
				m_Sources(Sources), m_Cursor(Cursor), m_CheckSemantics(CheckSemantics)
			{
			}

			void Parse(const SLayer &Layer, EDomain Domain)
			{
				const auto Text = Layer.m_Text;
				size_t Start = 0;
				if(Text.starts_with("mc;"))
				{
					Token(Layer, 0, 3, EToken::SEPARATOR, "mc;");
					Start = 3;
				}
				size_t Quote = std::string_view::npos;
				for(size_t At = Start; At < Text.size(); ++At)
				{
					const char Byte = Text[At];
					if(Escaped(Text, At, Text.size()))
						++At;
					else if(Byte == '"')
						Quote = Quote == std::string_view::npos ? At : std::string_view::npos;
					else if(Quote == std::string_view::npos && (Byte == ';' || Byte == '#'))
					{
						Statement(Layer, Domain, Start, At);
						if(Byte == '#')
						{
							Token(Layer, At, Text.size(), EToken::COMMENT, std::string(Text.substr(At)));
							if(AtCursor(Layer, At, Text.size()))
							{
								m_Result.m_Completion = {};
								m_Result.m_Completion.m_Role = ERole::COMMENT;
							}
							return;
						}
						Token(Layer, At, At + 1, EToken::SEPARATOR, ";");
						Start = At + 1;
					}
				}
				if(Quote != std::string_view::npos)
					Diagnose(EIssue::UNTERMINATED_QUOTE, Layer.Range(Quote, Quote + 1));
				Statement(Layer, Domain, Start, Text.size());
			}
		};
	} // namespace

	SAnalysis Analyze(std::string_view Line, std::optional<size_t> Cursor, const SSources &Sources, EDomain Domain, bool CheckSemantics)
	{
		CAnalyzer Analyzer(Sources, Cursor, CheckSemantics);
		Analyzer.Parse({Line}, Domain);
		return std::move(Analyzer.m_Result);
	}

	std::optional<SAnalysis> TryAnalyze(std::string_view Line, std::optional<size_t> Cursor, const SSources &Sources, EDomain Domain)
	try
	{
		return Analyze(Line, Cursor, Sources, Domain);
	}
	catch(const std::bad_alloc &)
	{
		return std::nullopt;
	}
	catch(const std::length_error &)
	{
		return std::nullopt;
	}

	bool IsNumber(std::string_view Value)
	{
		if(Value.starts_with('+') || Value.starts_with('-'))
			Value.remove_prefix(1);
		const size_t Exponent = Value.find_first_of("eE");
		const auto Mantissa = Value.substr(0, Exponent);
		const size_t Dot = Mantissa.find('.');
		if(Mantissa.empty() || Mantissa == "." || Mantissa.substr(0, Dot).find_first_not_of("0123456789") != std::string_view::npos ||
			(Dot != std::string_view::npos && Mantissa.substr(Dot + 1).find_first_not_of("0123456789") != std::string_view::npos))
			return false;
		if(Exponent == std::string_view::npos)
			return true;
		Value.remove_prefix(Exponent + 1);
		if(Value.starts_with('+') || Value.starts_with('-'))
			Value.remove_prefix(1);
		return !Value.empty() && Value.find_first_not_of("0123456789") == std::string_view::npos;
	}

	const SDiagnostic *PreferredDiagnostic(const std::vector<SDiagnostic> &vDiagnostics, size_t Cursor)
	{
		for(const auto &Diagnostic : vDiagnostics)
			if(Cursor >= Diagnostic.m_Range.m_RawStart && Cursor <= Diagnostic.m_Range.m_RawEnd)
				return &Diagnostic;
		return vDiagnostics.empty() ? nullptr : &vDiagnostics.front();
	}
} // namespace QmConsoleSyntax
