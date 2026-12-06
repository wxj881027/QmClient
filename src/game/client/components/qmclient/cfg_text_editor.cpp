#include <game/client/components/binds.h>
#include <game/client/components/qmclient/bind_editor.h>
#include <game/client/components/qmclient/bind_workshop.h>
#include <game/client/components/qmclient/cfg_text_editor.h>

#include <algorithm>
#include <cctype>

namespace qm_cfg_editor
{
	void CEditHistory::Record(std::string_view Text, size_t Cursor, size_t Start, size_t End)
	{
		if(!m_Revisions.empty() && m_Revisions[m_Index].m_Text == Text)
		{
			m_Revisions[m_Index].m_Cursor = Cursor;
			m_Revisions[m_Index].m_Start = Start;
			m_Revisions[m_Index].m_End = End;
			return;
		}
		if(!m_Revisions.empty())
			m_Revisions.resize(m_Index + 1);
		m_Revisions.push_back({std::string(Text), Cursor, Start, End});
		if(m_Revisions.size() > 128)
			m_Revisions.pop_front();
		m_Index = m_Revisions.size() - 1;
	}

	bool CEditHistory::CanStep(bool Redo) const
	{
		return Redo ? m_Index + 1 < m_Revisions.size() : m_Index > 0;
	}

	const SRevision *CEditHistory::Step(bool Redo)
	{
		if(!CanStep(Redo))
			return nullptr;
		m_Index = Redo ? m_Index + 1 : m_Index - 1;
		return &m_Revisions[m_Index];
	}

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
				if(Character == '\\' && Index + 1 < Line.size() && (Line[Index + 1] == '\\' || Line[Index + 1] == '"'))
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
			if(IsBind || EqualsNoCase(Head, "unbind"))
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
		case EIssue::INVALID_COMMAND: return "Invalid console command";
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

	std::vector<SIssueEntry> Validate(const std::string_view Text, const FKeyLookup &Lookup, const FCommandCheck &CheckCommand)
	{
		std::vector<SIssueEntry> vIssues;
		ForEachLine(Text, [&](const std::string_view Raw, const size_t LineNumber) {
			if(Raw.size() > MAX_LINE_BYTES)
			{
				vIssues.push_back({LineNumber, EIssue::LINE_TOO_LONG});
				return;
			}
			const auto Commands = qm_bind_editor::SplitCommands(Raw);
			if(!Commands.m_Complete)
			{
				vIssues.push_back({LineNumber, Tokenize(Raw).m_UnterminatedQuote ? EIssue::UNTERMINATED_QUOTE : EIssue::INVALID_COMMAND});
				return;
			}
			for(const std::string &Command : Commands.m_vCommands)
			{
				const SLine Line = ClassifyLine(Command);
				if(Line.m_Kind == ELineKind::INVALID)
					vIssues.push_back({LineNumber, Line.m_UnterminatedQuote ? EIssue::UNTERMINATED_QUOTE : EIssue::MISSING_KEY});
				else if(CheckCommand && !CheckCommand(Command.c_str()))
					vIssues.push_back({LineNumber, EIssue::INVALID_COMMAND});
				else if(Line.m_Kind == ELineKind::BIND || Line.m_Kind == ELineKind::UNBIND)
				{
					if(Line.m_Kind == ELineKind::BIND && CountBindNesting(Line.m_Command) > qm_bind_workshop::MAX_NESTING_DEPTH)
						vIssues.push_back({LineNumber, EIssue::TOO_MANY_NESTING});
					if(Lookup && !Lookup(Line.m_KeyName))
						vIssues.push_back({LineNumber, EIssue::UNKNOWN_KEY});
				}
			}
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

	std::string SanitizeCfgFileName(const std::string_view Name)
	{
		std::string Stem;
		bool LastDash = false;
		for(const char Character : Name)
		{
			const unsigned char Byte = static_cast<unsigned char>(Character);
			const bool Alnum = (Byte >= 'a' && Byte <= 'z') || (Byte >= 'A' && Byte <= 'Z') || (Byte >= '0' && Byte <= '9');
			if(Alnum || Byte == '_' || Byte == '-')
			{
				Stem.push_back(static_cast<char>(std::tolower(Byte)));
				LastDash = false;
			}
			else if(Byte == '.')
			{
				// 点只保留在名字内部：既保住 .cfg 后缀，又不产出 ".cfg" / ".." 这类名字。
				if(!Stem.empty() && Stem.back() != '-' && Stem.back() != '.')
					Stem.push_back('.');
			}
			else if(!LastDash && !Stem.empty())
			{
				Stem.push_back('-');
				LastDash = true;
			}
		}
		while(!Stem.empty() && (Stem.back() == '-' || Stem.back() == '.'))
			Stem.pop_back();
		if(Stem.empty())
			return {};
		// 已有 .cfg 后缀就保留，否则补一个；其它后缀按名字的一部分处理。
		if(Stem.size() >= 4 && Stem.compare(Stem.size() - 4, 4, ".cfg") == 0)
			return Stem;
		return Stem + ".cfg";
	}

	std::string BuildCfgPath(const std::string_view Name)
	{
		std::string_view Stem = Name;
		// 允许直接传「qm_bind/x.cfg」：只取文件名部分，目录一律由本层给。
		const size_t Slash = Stem.find_last_of("/\\");
		if(Slash != std::string_view::npos)
			Stem = Stem.substr(Slash + 1);
		const std::string FileName = SanitizeCfgFileName(Stem);
		if(FileName.empty())
			return {};
		return std::string(CFG_FOLDER) + "/" + FileName;
	}

	bool IsOwnedCfgPath(const std::string_view Path)
	{
		if(Path.empty())
			return false;
		if(Path.find('\\') != std::string_view::npos || Path.find("..") != std::string_view::npos)
			return false;
		if(Path.front() == '/' || (Path.size() > 1 && Path[1] == ':'))
			return false;
		// 前缀只认 qm_bind/：拼成一个 std::string 再比较，string_view 没有 operator+。
		const std::string Prefix = std::string(CFG_FOLDER) + "/";
		if(Path.size() <= Prefix.size() || Path.compare(0, Prefix.size(), Prefix) != 0)
			return false;
		const std::string_view Leaf = Path.substr(Prefix.size());
		if(Leaf.find_first_of("/:\r\n") != std::string_view::npos || Leaf.find('\0') != std::string_view::npos)
			return false;
		return Leaf.size() > 4 && EqualsNoCase(Leaf.substr(Leaf.size() - 4), ".cfg");
	}

	std::string ExecCommandForPath(const std::string_view Path)
	{
		if(!IsOwnedCfgPath(Path))
			return {};
		if(Path.find_first_of(" \t\";#") != std::string_view::npos)
			return "exec " + qm_bind_editor::QuoteArgument(Path);
		return "exec " + std::string(Path);
	}

	std::vector<int> VisualLineStarts(std::string_view Text, const std::function<int(std::string_view)> &Measure)
	{
		std::vector<int> vStarts{0};
		ForEachLine(Text, [&](std::string_view Line, size_t) {
			const bool EndsWithNewline = Line.data() + Line.size() < Text.data() + Text.size();
			const std::string_view Span(Line.data(), Line.size() + (EndsWithNewline ? 1 : 0));
			const int Rows = Span.empty() ? 1 : Measure(Span) - (EndsWithNewline ? 1 : 0);
			vStarts.push_back(vStarts.back() + std::max(1, Rows));
		});
		return vStarts;
	}

	float RowTopFor(const float FirstRowTopY, const float ScrollOffsetY, const int RowIndex, const float RowStep)
	{
		return FirstRowTopY - ScrollOffsetY + static_cast<float>(RowIndex) * RowStep;
	}

	namespace
	{
		bool IsWordChar(const unsigned char Byte)
		{
			return (Byte >= 'a' && Byte <= 'z') || (Byte >= 'A' && Byte <= 'Z') || (Byte >= '0' && Byte <= '9') ||
			       Byte == '_' || Byte == '-' || Byte == '.' || Byte == '/' || Byte == '+' || Byte == ':';
		}
	} // namespace

	std::string WordAt(const std::string_view Text, const size_t Cursor, size_t &rWordStart)
	{
		const size_t Offset = std::min(Cursor, Text.size());
		size_t Start = Offset;
		while(Start > 0 && IsWordChar(static_cast<unsigned char>(Text[Start - 1])))
			--Start;
		rWordStart = Start;
		return std::string(Text.substr(Start, Offset - Start));
	}

	bool MatchesCompletion(const std::string_view Candidate, const std::string_view Prefix)
	{
		if(Prefix.empty() || Candidate.size() < Prefix.size())
			return false;
		return EqualsNoCase(Candidate.substr(0, Prefix.size()), Prefix);
	}

	std::string ApplyCompletion(const std::string_view Text, const size_t WordStart, const size_t Cursor, const std::string_view Suggestion)
	{
		const size_t Start = std::min(WordStart, Text.size());
		const size_t End = std::min(Cursor, Text.size());
		std::string Result;
		Result.reserve(Text.size() - (End - Start) + Suggestion.size());
		Result.append(Text.substr(0, Start));
		Result.append(Suggestion);
		Result.append(Text.substr(End));
		return Result;
	}

	std::vector<SExecRef> CollectExecRefs(const std::string_view Text)
	{
		std::vector<SExecRef> vRefs;
		const auto CollectExec = [&vRefs](std::string_view Command, size_t LineNumber, bool Deferred) {
			const size_t Space = Command.find_first_of(" \t\r");
			if(Space == std::string_view::npos || !EqualsNoCase(Command.substr(0, Space), "exec"))
				return;
			const size_t PathBegin = Command.find_first_not_of(" \t\r", Space);
			if(PathBegin == std::string_view::npos)
				return;
			const std::string_view Argument = Command.substr(PathBegin);
			if(Argument.front() != '"')
				vRefs.push_back({LineNumber, std::string(Argument), Deferred});
			else
			{
				const auto Tokens = Tokenize(Argument);
				if(!Tokens.m_UnterminatedQuote && !Tokens.m_vTokens.empty() && !Tokens.m_vTokens.front().empty())
					vRefs.push_back({LineNumber, Tokens.m_vTokens.front(), Deferred});
			}
		};
		ForEachLine(Text, [&](std::string_view Raw, size_t LineNumber) {
			for(const std::string &Command : qm_bind_editor::SplitCommands(Raw).m_vCommands)
			{
				CollectExec(Command, LineNumber, false);
				const SLine Line = ClassifyLine(Command);
				if(Line.m_Kind == ELineKind::BIND)
					for(const std::string &Bound : qm_bind_editor::SplitCommands(Line.m_Command).m_vCommands)
						CollectExec(Bound, LineNumber, true);
			}
		});
		return vRefs;
	}

	bool ExecsItself(const std::string_view Text, const std::string_view OwnPath)
	{
		if(OwnPath.empty())
			return false;
		for(const SExecRef &Ref : CollectExecRefs(Text))
		{
			if(Ref.m_Deferred)
				continue;
#if defined(CONF_FAMILY_WINDOWS)
			std::string Path = Ref.m_Path;
			std::replace(Path.begin(), Path.end(), '\\', '/');
			if(EqualsNoCase(Path, OwnPath))
#else
			if(Ref.m_Path == OwnPath)
#endif
				return true;
		}
		return false;
	}

	namespace
	{
		bool IsCfgWordChar(const unsigned char Byte)
		{
			return (Byte >= 'a' && Byte <= 'z') || (Byte >= 'A' && Byte <= 'Z') || (Byte >= '0' && Byte <= '9') ||
			       Byte == '_' || Byte == '-' || Byte == '.' || Byte == '/' || Byte == '+' || Byte == ':';
		}

		bool EndsWithCfg(const std::string_view Word)
		{
			return Word.size() > 4 && EqualsNoCase(Word.substr(Word.size() - 4), ".cfg");
		}
	} // namespace

	std::vector<SSyntaxSpan> SyntaxSpans(const std::string_view Text)
	{
		std::vector<SSyntaxSpan> vSpans;
		const char *pCursor = Text.data();
		const char *pEnd = Text.data() + Text.size();
		bool InComment = false;
		bool InQuotes = false;
		size_t StringStart = 0;
		// 当前行已经出现过的词数：第 1 个决定整行语法，第 2 个在 bind/unbind 里是键名。
		int LineWordIndex = 0;
		bool LineIsBind = false;
		bool LineIsExec = false;

		const auto CloseString = [&]() {
			if(InQuotes)
			{
				InQuotes = false;
				vSpans.push_back({StringStart, static_cast<size_t>(pCursor - Text.data()) - StringStart, ESyntaxKind::STRING});
			}
		};

		while(pCursor < pEnd)
		{
			const unsigned char Byte = static_cast<unsigned char>(*pCursor);
			if(Byte == '\n')
			{
				// 引号跨行不合法，行尾强制收口，避免整段后面全被涂成字符串色。
				CloseString();
				InComment = false;
				LineWordIndex = 0;
				LineIsBind = false;
				LineIsExec = false;
				++pCursor;
				continue;
			}
			if(Byte == '\r')
			{
				++pCursor;
				continue;
			}
			if(InComment)
			{
				// 非 ASCII 注释也要按「一个字」计数，否则后面的行整体错位。
				if(Byte >= 0x80)
					str_utf8_decode(&pCursor);
				else
					++pCursor;
				continue;
			}
			if(Byte == ' ' || Byte == '\t')
			{
				++pCursor;
				continue;
			}
			const size_t Offset = pCursor - Text.data();
			if(Byte == '#' && !InQuotes)
			{
				CloseString();
				InComment = true;
				for(; pCursor < pEnd && *pCursor != '\n' && *pCursor != '\r';)
					++pCursor;
				vSpans.push_back({Offset, static_cast<size_t>(pCursor - Text.data()) - Offset, ESyntaxKind::COMMENT});
				continue;
			}
			if(InQuotes && Byte == '\\' && pCursor + 1 < pEnd && (pCursor[1] == '"' || pCursor[1] == '\\'))
			{
				pCursor += 2;
				continue;
			}
			if(Byte == '"')
			{
				if(InQuotes)
				{
					// 先吃掉收尾引号再收口：两侧引号与正文同色，边界不会露出一个默认色字符。
					++pCursor;
					CloseString();
				}
				else
				{
					InQuotes = true;
					StringStart = Offset;
					++pCursor;
				}
				continue;
			}
			if(InQuotes)
			{
				if(Byte >= 0x80)
					str_utf8_decode(&pCursor);
				else
					++pCursor;
				continue;
			}
			if(Byte == ';')
			{
				LineWordIndex = 0;
				LineIsBind = false;
				LineIsExec = false;
			}
			if(IsCfgWordChar(Byte))
			{
				const char *pWordStart = pCursor;
				while(pCursor < pEnd)
				{
					const unsigned char Inner = static_cast<unsigned char>(*pCursor);
					if(Inner == '\n' || Inner == '\r' || Inner == ' ' || Inner == '\t' || Inner == '#' || Inner == '"' || !IsCfgWordChar(Inner))
						break;
					++pCursor;
				}
				const std::string_view Word(pWordStart, static_cast<size_t>(pCursor - pWordStart));
				++LineWordIndex;
				if(LineWordIndex == 1)
				{
					LineIsBind = EqualsNoCase(Word, "bind") || EqualsNoCase(Word, "unbind");
					LineIsExec = EqualsNoCase(Word, "exec");
					vSpans.push_back({Offset, Word.size(), ESyntaxKind::KEYWORD});
				}
				else if(LineWordIndex == 2)
				{
					if(LineIsBind)
						vSpans.push_back({Offset, Word.size(), ESyntaxKind::KEY});
					else if(LineIsExec || EndsWithCfg(Word))
						vSpans.push_back({Offset, Word.size(), ESyntaxKind::PATH});
				}
				else if(EndsWithCfg(Word))
				{
					vSpans.push_back({Offset, Word.size(), ESyntaxKind::PATH});
				}
				continue;
			}
			// 标点、转义等其余字节原样跳过：只影响序号，不着色。
			if(Byte >= 0x80)
				str_utf8_decode(&pCursor);
			else
				++pCursor;
		}
		CloseString();
		return vSpans;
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
