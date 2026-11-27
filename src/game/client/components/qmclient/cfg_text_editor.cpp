#include <game/client/components/binds.h>
#include <game/client/components/qmclient/bind_editor.h>
#include <game/client/components/qmclient/bind_workshop.h>
#include <game/client/components/qmclient/cfg_text_editor.h>

#include <algorithm>
#include <cctype>

namespace qm_cfg_editor
{
	static_assert(MAX_LINE_BYTES == qm_bind_editor::MAX_CONFIG_LINE_BYTES, "cfg editor must share the config line limit");

	namespace
	{
		bool IsSpace(const char Character)
		{
			return Character == ' ' || Character == '\t' || Character == '\r';
		}

		// 逐行回调：把「原始字节」和「行号（1 起）」一起交出去，长度不重复扫。
		template<typename F>
		void ForEachLine(const std::string_view Text, F &&Callback)
		{
			size_t Start = 0;
			size_t LineNumber = 0;
			while(true)
			{
				const size_t End = Text.find('\n', Start);
				const size_t Length = End == std::string_view::npos ? Text.size() - Start : End - Start;
				++LineNumber;
				Callback(Text.substr(Start, Length), LineNumber);
				if(End == std::string_view::npos)
					break;
				Start = End + 1;
			}
		}

		struct STokenList
		{
			std::vector<std::string> m_vTokens;
			bool m_UnterminatedQuote = false;
		};

		// 与控制台同一套切分规则：空白分隔、双引号成组、反斜杠转义下一个字符，
		// 引号外的 '#' 结束整行。引号未闭合时只标记，不产出半条命令。
		STokenList Tokenize(const std::string_view Line)
		{
			STokenList Out;
			std::string Current;
			bool InQuotes = false;
			bool HasToken = false;
			for(size_t Index = 0; Index < Line.size(); ++Index)
			{
				const char Character = Line[Index];
				if(!InQuotes && Character == '#')
					break;
				if(Character == '\\' && Index + 1 < Line.size())
				{
					Current.push_back(Line[++Index]);
					HasToken = true;
					continue;
				}
				if(Character == '"')
				{
					InQuotes = !InQuotes;
					HasToken = true;
					continue;
				}
				if(!InQuotes && IsSpace(Character))
				{
					if(HasToken)
					{
						Out.m_vTokens.push_back(Current);
						Current.clear();
						HasToken = false;
					}
					continue;
				}
				Current.push_back(Character);
				HasToken = true;
			}
			if(InQuotes)
				Out.m_UnterminatedQuote = true;
			if(HasToken)
				Out.m_vTokens.push_back(Current);
			return Out;
		}

		bool EqualsNoCase(const std::string_view Left, const std::string_view Right)
		{
			if(Left.size() != Right.size())
				return false;
			for(size_t Index = 0; Index < Left.size(); ++Index)
			{
				if(std::tolower(static_cast<unsigned char>(Left[Index])) != std::tolower(static_cast<unsigned char>(Right[Index])))
					return false;
			}
			return true;
		}

		std::string JoinTokens(const std::vector<std::string> &vTokens, const size_t From)
		{
			std::string Result;
			for(size_t Index = From; Index < vTokens.size(); ++Index)
			{
				if(!Result.empty())
					Result.push_back(' ');
				Result += vTokens[Index];
			}
			return Result;
		}

		int CountBindNesting(const std::string_view Command)
		{
			// 与 qm_bind_workshop::FindCfgViolation 同一口径：只有「bind 内再 bind」加深层数。
			std::string Lowered(Command);
			std::transform(Lowered.begin(), Lowered.end(), Lowered.begin(), [](const unsigned char Character) {
				return static_cast<char>(std::tolower(Character));
			});
			int Count = 0;
			size_t Position = 0;
			while((Position = Lowered.find("bind ", Position)) != std::string::npos)
			{
				++Count;
				Position += 5;
			}
			return Count;
		}

		SLine ClassifyLine(const std::string_view Raw)
		{
			SLine Line;
			size_t Begin = 0;
			while(Begin < Raw.size() && IsSpace(Raw[Begin]))
				++Begin;
			if(Begin >= Raw.size())
			{
				Line.m_Kind = ELineKind::BLANK;
				return Line;
			}
			if(Raw[Begin] == '#')
			{
				Line.m_Kind = ELineKind::COMMENT;
				return Line;
			}

			const STokenList Tokens = Tokenize(Raw.substr(Begin));
			if(Tokens.m_UnterminatedQuote)
			{
				Line.m_Kind = ELineKind::INVALID;
				Line.m_UnterminatedQuote = true;
				return Line;
			}
			if(Tokens.m_vTokens.empty())
			{
				Line.m_Kind = ELineKind::BLANK;
				return Line;
			}

			const std::string &Head = Tokens.m_vTokens[0];
			const bool IsBind = EqualsNoCase(Head, "bind");
			if(IsBind || EqualsNoCase(Head, "unbind") || EqualsNoCase(Head, "unbindall"))
			{
				if(Tokens.m_vTokens.size() < 2 || Tokens.m_vTokens[1].empty())
				{
					Line.m_Kind = ELineKind::INVALID;
					return Line;
				}
				Line.m_Kind = IsBind ? ELineKind::BIND : ELineKind::UNBIND;
				Line.m_KeyName = Tokens.m_vTokens[1];
				if(IsBind)
					Line.m_Command = JoinTokens(Tokens.m_vTokens, 2);
				return Line;
			}
			Line.m_Kind = ELineKind::OTHER;
			return Line;
		}
	} // namespace

	const char *IssueMessage(const EIssue Issue)
	{
		switch(Issue)
		{
		case EIssue::LINE_TOO_LONG: return "Line is too long";
		case EIssue::UNTERMINATED_QUOTE: return "Quote is not closed";
		case EIssue::TOO_MANY_NESTING: return "Too many nested binds";
		case EIssue::MISSING_KEY: return "Missing key name";
		case EIssue::UNKNOWN_KEY: return "Unknown key name";
		}
		return "";
	}

	std::vector<SLine> SplitLines(const std::string_view Text)
	{
		std::vector<SLine> vLines;
		ForEachLine(Text, [&vLines](const std::string_view Raw, const size_t) {
			vLines.push_back(ClassifyLine(Raw));
		});
		return vLines;
	}

	std::vector<SBindRequest> CollectBindRequests(const std::string_view Text, std::vector<SIssueEntry> *pIssues)
	{
		std::vector<SBindRequest> vRequests;
		ForEachLine(Text, [&vRequests, pIssues](const std::string_view Raw, const size_t LineNumber) {
			const SLine Line = ClassifyLine(Raw);
			if(Line.m_Kind == ELineKind::INVALID)
			{
				if(pIssues != nullptr)
					pIssues->push_back({LineNumber, Line.m_UnterminatedQuote ? EIssue::UNTERMINATED_QUOTE : EIssue::MISSING_KEY});
				return;
			}
			if(Line.m_Kind != ELineKind::BIND && Line.m_Kind != ELineKind::UNBIND)
				return;
			SBindRequest Request;
			Request.m_Line = LineNumber;
			Request.m_KeyName = Line.m_KeyName;
			// unbind 用空命令表达，写回时等价于清除该槽位。
			if(Line.m_Kind == ELineKind::BIND)
				Request.m_Command = Line.m_Command;
			vRequests.push_back(std::move(Request));
		});
		return vRequests;
	}

	std::vector<SIssueEntry> Validate(const std::string_view Text, const FKeyLookup &Lookup)
	{
		std::vector<SIssueEntry> vIssues;
		ForEachLine(Text, [&vIssues, &Lookup](const std::string_view Raw, const size_t LineNumber) {
			if(Raw.size() > MAX_LINE_BYTES)
				vIssues.push_back({LineNumber, EIssue::LINE_TOO_LONG});
			const SLine Line = ClassifyLine(Raw);
			if(Line.m_Kind == ELineKind::INVALID)
			{
				// 引号没闭合优先报，它的修法就是补引号；缺键名的行再报缺键名。
				vIssues.push_back({LineNumber, Line.m_UnterminatedQuote ? EIssue::UNTERMINATED_QUOTE : EIssue::MISSING_KEY});
				return;
			}
			if(Line.m_Kind != ELineKind::BIND && Line.m_Kind != ELineKind::UNBIND)
				return;
			if(Line.m_Kind == ELineKind::BIND && CountBindNesting(Line.m_Command) > qm_bind_workshop::MAX_NESTING_DEPTH)
				vIssues.push_back({LineNumber, EIssue::TOO_MANY_NESTING});
			if(Lookup && !Lookup(Line.m_KeyName))
				vIssues.push_back({LineNumber, EIssue::UNKNOWN_KEY});
		});
		return vIssues;
	}

	size_t CountLines(const std::string_view Text)
	{
		// 与 SplitLines 同一口径：结尾换行之后仍有一行空行（光标停在那里），
		// 行号槽与状态栏的行数必须一致，否则行号会缺最后一行。
		return static_cast<size_t>(std::count(Text.begin(), Text.end(), '\n')) + 1;
	}

	void CaretLineColumn(const std::string_view Text, const size_t CursorOffset, size_t &rLine, size_t &rColumn)
	{
		const size_t Offset = std::min(CursorOffset, Text.size());
		size_t Line = 1;
		size_t LineStart = 0;
		for(size_t Index = 0; Index < Offset; ++Index)
		{
			if(Text[Index] == '\n')
			{
				++Line;
				LineStart = Index + 1;
			}
		}
		rLine = Line;
		rColumn = Offset - LineStart + 1;
	}

	std::string BuildDocument(const std::string_view KeyName, const std::string_view Command)
	{
		if(Command.empty())
			return "unbind " + std::string(KeyName) + "\n";
		return qm_bind_editor::BindCommand(KeyName, Command) + "\n";
	}

	SKeySlot ParseKeySlot(const std::string_view KeyName, const FFindKey &FindKey)
	{
		SKeySlot Slot;
		if(!FindKey || KeyName.empty())
			return Slot;
		// 前缀只认 ctrl/alt/shift/gui，且必须是「修饰键+」形式；其余整段当键名交给输入层。
		std::string_view Remainder = KeyName;
		while(true)
		{
			const size_t Plus = Remainder.find('+');
			if(Plus == std::string_view::npos || Plus + 1 >= Remainder.size())
				break;
			const std::string_view Prefix = Remainder.substr(0, Plus);
			int Bit = -1;
			if(EqualsNoCase(Prefix, "ctrl"))
				Bit = KeyModifier::CTRL;
			else if(EqualsNoCase(Prefix, "alt"))
				Bit = KeyModifier::ALT;
			else if(EqualsNoCase(Prefix, "shift"))
				Bit = KeyModifier::SHIFT;
			else if(EqualsNoCase(Prefix, "gui") || EqualsNoCase(Prefix, "win"))
				Bit = KeyModifier::GUI;
			if(Bit < 0)
				break;
			Slot.m_ModifierMask |= 1 << Bit;
			Remainder = Remainder.substr(Plus + 1);
		}
		const std::string BareName(Remainder);
		const int Key = FindKey(BareName);
		// Escape 不允许绑定，和 CBinds::GetBindSlot 的收敛保持一致。
		Slot.m_Key = Key == KEY_ESCAPE ? 0 : Key;
		return Slot;
	}
} // namespace qm_cfg_editor
