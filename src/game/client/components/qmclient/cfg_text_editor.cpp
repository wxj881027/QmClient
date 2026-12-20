#include <base/fs_path.h>
#include <base/system.h>

#include <game/client/components/binds.h>
#include <game/client/components/qmclient/bind_editor.h>
#include <game/client/components/qmclient/bind_workshop.h>
#include <game/client/components/qmclient/cfg_text_editor.h>

#include <algorithm>
#include <cctype>
#include <cmath>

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

		bool ValidPathComponent(const std::string_view Name)
		{
			return !Name.empty() && Name.back() != '.' && Name.back() != ' ' &&
			       Name.find_first_of("\\/:\"<>|?*") == std::string_view::npos &&
			       std::none_of(Name.begin(), Name.end(), [](unsigned char Byte) { return Byte < ' ' || Byte == 127; });
		}

		bool IsOwnedCfgFolder(std::string_view Folder)
		{
			size_t Slash = Folder.find('/');
			if(Folder.substr(0, Slash) != CFG_FOLDER)
				return false;
			while(Slash != std::string_view::npos)
			{
				Folder.remove_prefix(Slash + 1);
				Slash = Folder.find('/');
				if(!ValidPathComponent(Folder.substr(0, Slash)))
					return false;
			}
			return true;
		}

		void ScanCfgFolder(const std::filesystem::path &FullPath, const std::string &RelativePath, int Depth, std::vector<SCfgTreeEntry> &vTree)
		{
			std::error_code Error;
			std::vector<SCfgTreeEntry> vEntries;
			for(std::filesystem::directory_iterator It(FullPath, Error), End; !Error && It != End; It.increment(Error))
			{
				std::error_code StatusError;
				// 不沿链接进入其他目录，避免读出库外文件或形成循环。
				const auto Status = It->symlink_status(StatusError);
				const bool IsDirectory = std::filesystem::is_directory(Status);
				if(StatusError || (!IsDirectory && !std::filesystem::is_regular_file(Status)))
					continue;
				const auto NameUtf8 = It->path().filename().u8string();
				const std::string Name(reinterpret_cast<const char *>(NameUtf8.data()), NameUtf8.size());
				if(!str_utf8_check(Name.c_str()) || !ValidPathComponent(Name) || It->path().u8string().size() >= IO_MAX_PATH_LENGTH)
					continue;
				std::string Path = RelativePath;
				Path += '/';
				Path += Name;
				if(IsDirectory || IsOwnedCfgPath(Path))
					vEntries.push_back({Path, Depth, IsDirectory});
			}
			std::sort(vEntries.begin(), vEntries.end(), [](const SCfgTreeEntry &Left, const SCfgTreeEntry &Right) {
				if(Left.m_IsDirectory != Right.m_IsDirectory)
					return Left.m_IsDirectory;
				return Left.m_Path < Right.m_Path;
			});
			for(const SCfgTreeEntry &Entry : vEntries)
			{
				vTree.push_back(Entry);
				if(Entry.m_IsDirectory)
				{
					const std::string_view Name = std::string_view(Entry.m_Path).substr(RelativePath.size() + 1);
					ScanCfgFolder(FullPath / fs_path_from_utf8(Name), Entry.m_Path, Depth + 1, vTree);
				}
			}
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
		case EIssue::COMMAND_SYNTAX: break;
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
					pIssues->push_back({LineNumber, Line.m_UnterminatedQuote ? EIssue::UNTERMINATED_QUOTE : EIssue::MISSING_KEY, std::nullopt});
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

	SLineAnalysis AnalyzeLine(std::string_view Text, size_t Line, const QmConsoleSyntax::SSources &Sources, std::optional<size_t> Cursor)
	{
		SLineAnalysis Result;
		if(Text.size() > MAX_LINE_BYTES)
			Result.m_vIssues.push_back({Line, EIssue::LINE_TOO_LONG, std::nullopt});
		Result.m_Syntax = QmConsoleSyntax::Analyze(Text, Cursor, Sources);
		for(const auto &Diagnostic : Result.m_Syntax.m_vDiagnostics)
		{
			using ESyntaxIssue = QmConsoleSyntax::EIssue;
			EIssue Issue = EIssue::COMMAND_SYNTAX;
			switch(Diagnostic.m_Issue)
			{
			case ESyntaxIssue::UNTERMINATED_QUOTE: Issue = EIssue::UNTERMINATED_QUOTE; break;
			case ESyntaxIssue::TOO_MANY_NESTING: Issue = EIssue::TOO_MANY_NESTING; break;
			case ESyntaxIssue::INVALID_KEY: Issue = Diagnostic.m_Value.empty() ? EIssue::MISSING_KEY : EIssue::UNKNOWN_KEY; break;
			case ESyntaxIssue::MISSING_ARGUMENT:
				if(Diagnostic.m_Value == "key")
					Issue = EIssue::MISSING_KEY;
				break;
			default: break;
			}
			Result.m_vIssues.push_back({Line, Issue, Diagnostic});
		}
		return Result;
	}

	std::vector<SIssueEntry> Validate(const std::string_view Text, const FKeyLookup &Lookup)
	{
		std::vector<SIssueEntry> vIssues;
		QmConsoleSyntax::SSources Sources;
		Sources.m_IsValidKey = Lookup;
		ForEachLine(Text, [&](std::string_view Raw, size_t Line) {
			for(auto &Issue : AnalyzeLine(Raw, Line, Sources).m_vIssues)
			{
				if(Issue.m_Issue != EIssue::COMMAND_SYNTAX)
					vIssues.push_back(std::move(Issue));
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

	namespace
	{
		size_t LineStart(std::string_view Text, size_t Pos)
		{
			return Pos == 0 ? 0 : Text.rfind('\n', Pos - 1) + 1;
		}

		size_t NextLine(std::string_view Text, size_t Pos)
		{
			const size_t Break = Text.find('\n', Pos);
			return Break == std::string_view::npos ? Text.size() : Break + 1;
		}

		size_t LineEnd(std::string_view Text, size_t Pos)
		{
			const size_t Break = Text.find('\n', Pos);
			if(Break == std::string_view::npos)
				return Text.size();
			return Break > 0 && Text[Break - 1] == '\r' ? Break - 1 : Break;
		}

		size_t LastSelectedLine(std::string_view Text, SSelection Selection)
		{
			const size_t End = Selection.End();
			return LineStart(Text, End > Selection.Start() && Text[End - 1] == '\n' ? End - 1 : End);
		}

		bool Continuation(char C)
		{
			return (static_cast<unsigned char>(C) & 0xc0) == 0x80;
		}

		size_t CharacterCount(std::string_view Text)
		{
			return std::count_if(Text.begin(), Text.end(), [](char C) { return !Continuation(C); });
		}
	}

	EEscapeAction EscapeAction(bool Composing, bool Completion, bool Tool, bool Conflict, SSelection Selection)
	{
		if(Composing)
			return EEscapeAction::KEEP_FOCUS;
		if(Completion)
			return EEscapeAction::CLOSE_COMPLETION;
		if(Tool)
			return EEscapeAction::CLOSE_TOOL;
		if(Conflict)
			return EEscapeAction::CLOSE_CONFLICT;
		return Selection.Start() != Selection.End() ? EEscapeAction::CLEAR_SELECTION : EEscapeAction::KEEP_FOCUS;
	}

	SSelection MoveCaret(std::string_view Text, SSelection Selection, EMove Move, bool Extend,
		std::optional<size_t> &PreferredColumn, size_t Rows)
	{
		size_t Pos = Selection.m_Cursor;
		size_t Start = LineStart(Text, Pos);
		if(Move == EMove::UP || Move == EMove::DOWN)
		{
			if(!PreferredColumn)
				PreferredColumn = CharacterCount(Text.substr(Start, Pos - Start));
			for(size_t Row = 0; Row < Rows; ++Row)
			{
				if(Move == EMove::UP)
				{
					if(Start == 0)
						break;
					Start = LineStart(Text, Start - 1);
				}
				else
				{
					const size_t Break = Text.find('\n', Start);
					if(Break == std::string_view::npos)
						break;
					Start = Break + 1;
				}
			}
			const size_t End = LineEnd(Text, Start);
			Pos = Start;
			for(size_t Column = 0; Column < *PreferredColumn && Pos < End; ++Column)
			{
				++Pos;
				while(Pos < End && Continuation(Text[Pos]))
					++Pos;
			}
		}
		else
		{
			PreferredColumn.reset();
			if(Move == EMove::HOME)
			{
				size_t First = Start;
				while(First < Text.size() && (Text[First] == ' ' || Text[First] == '\t'))
					++First;
				Pos = Pos == First ? Start : First;
			}
			else if(Move == EMove::END)
				Pos = LineEnd(Text, Pos);
			else
				Pos = Move == EMove::FIRST ? 0 : Text.size();
		}
		return {Extend ? Selection.m_Anchor : Pos, Pos};
	}

	SSelection SelectLines(std::string_view Text, SSelection Selection)
	{
		const size_t Start = LineStart(Text, Selection.Start());
		const size_t End = NextLine(Text, LastSelectedLine(Text, Selection));
		return Selection.m_Cursor < Selection.m_Anchor ? SSelection{End, Start} : SSelection{Start, End};
	}

	SSelection SelectWord(std::string_view Text, size_t Cursor)
	{
		const size_t Start = LineStart(Text, Cursor);
		const size_t End = LineEnd(Text, Cursor);
		if(Start == End)
			return {Start, Start};
		size_t Left = std::min(Cursor, End - 1);
		const auto Kind = [](unsigned char C) {
			if(C == ' ' || C == '\t')
				return 0;
			if(C >= 0x80 || std::isalnum(C) || C == '_')
				return 1;
			return 2;
		};
		const int Class = Kind(Text[Left]);
		size_t Right = Left + 1;
		if(Class != 2)
		{
			while(Left > Start && Kind(Text[Left - 1]) == Class)
				--Left;
			while(Right < End && Kind(Text[Right]) == Class)
				++Right;
		}
		return {Left, Right};
	}

	SEdit Paste(std::string_view Text, SSelection Selection, std::string_view Clipboard)
	{
		const size_t Kept = Text.size() - (Selection.End() - Selection.Start());
		if(Kept > MAX_DOCUMENT_BYTES)
			return {std::string(Text), Selection, Kept - MAX_DOCUMENT_BYTES};
		if(Clipboard.empty())
			return {std::string(Text), Selection};
		if(Clipboard.size() > MAX_DOCUMENT_BYTES - Kept)
			return {std::string(Text), Selection, Clipboard.size() - (MAX_DOCUMENT_BYTES - Kept)};
		std::string Result(Text);
		Result.replace(Selection.Start(), Selection.End() - Selection.Start(), Clipboard);
		const size_t Cursor = Selection.Start() + Clipboard.size();
		return {std::move(Result), {Cursor, Cursor}};
	}

	SEdit EditLines(std::string_view Text, SSelection Selection, ELineEdit Action)
	{
		const size_t Start = LineStart(Text, Selection.Start());
		const size_t Last = LastSelectedLine(Text, Selection);
		const size_t End = LineEnd(Text, Last);
		const size_t Next = NextLine(Text, Last);
		const auto Break = Text.find("\r\n") == std::string_view::npos ? "\n" : "\r\n";
		SEdit Edit{std::string(Text), Selection};
		auto &Result = Edit.m_Text;
		auto &Range = Edit.m_Selection;
		if(Action == ELineEdit::NEW_LINE)
		{
			const size_t At = LineEnd(Text, Selection.m_Cursor);
			Result.insert(At, Break);
			Range = {At + str_length(Break), At + str_length(Break)};
		}
		else if(Action == ELineEdit::DELETE_LINES)
		{
			size_t From = Start;
			if(End == Text.size() && Start > 0)
				From = LineEnd(Text, Start - 1);
			Result.erase(From, Next - From);
			Range = {From, From};
		}
		else if(Action == ELineEdit::INDENT && Selection.Start() == Selection.End())
		{
			Result.insert(Selection.m_Cursor, "\t");
			Range = {Selection.m_Cursor + 1, Selection.m_Cursor + 1};
		}
		else if(Action == ELineEdit::INDENT || Action == ELineEdit::UNINDENT)
		{
			Result.clear();
			Result.append(Text.substr(0, Start));
			const auto Adjust = [&](size_t Pos, size_t Remove, size_t Add, size_t &Offset) {
				if(Offset >= Pos)
					Offset = Offset - std::min(Remove, Offset - Pos) + Add;
			};
			for(size_t Pos = Start; Pos <= Last;)
			{
				const size_t After = NextLine(Text, Pos);
				size_t Remove = 0;
				const bool Indent = Action == ELineEdit::INDENT;
				if(!Indent)
				{
					if(Pos < Text.size() && Text[Pos] == '\t')
						Remove = 1;
					else
						while(Remove < 4 && Pos + Remove < Text.size() && Text[Pos + Remove] == ' ')
							++Remove;
				}
				Adjust(Result.size(), Remove, Indent, Range.m_Anchor);
				Adjust(Result.size(), Remove, Indent, Range.m_Cursor);
				if(Indent)
					Result += '\t';
				Result.append(Text.substr(Pos + Remove, After - Pos - Remove));
				if(Pos == Last)
					break;
				Pos = After;
			}
			Result.append(Text.substr(Next));
		}
		else
		{
			const std::string Block(Text.substr(Start, End - Start));
			size_t Target = Start;
			if(Action == ELineEdit::MOVE_UP && Start > 0)
			{
				Target = LineStart(Text, Start - 1);
				const size_t PrevEnd = LineEnd(Text, Start - 1);
				Result.replace(Target, End - Target, Block + std::string(Text.substr(PrevEnd, Start - PrevEnd)) + std::string(Text.substr(Target, PrevEnd - Target)));
			}
			else if(Action == ELineEdit::MOVE_DOWN && End < Text.size())
			{
				const size_t NextEnd = LineEnd(Text, Next);
				const std::string Prefix = std::string(Text.substr(Next, NextEnd - Next)) + std::string(Text.substr(End, Next - End));
				Result.replace(Start, NextEnd - Start, Prefix + Block);
				Target += Prefix.size();
			}
			else if(Action == ELineEdit::COPY_UP || Action == ELineEdit::COPY_DOWN)
			{
				Result.insert(End, Break + Block);
				if(Action == ELineEdit::COPY_DOWN)
					Target += Block.size() + str_length(Break);
			}
			// 选区可包含末尾换行。移动到文末时该换行可能已不存在。
			const auto Translate = [&](size_t Pos) {
				return Pos > End ? NextLine(Result, Target + Block.size()) : Target + (Pos - Start);
			};
			Range = {Translate(Selection.m_Anchor), Translate(Selection.m_Cursor)};
		}
		if(Result.size() > MAX_DOCUMENT_BYTES)
			return {std::string(Text), Selection, Result.size() - MAX_DOCUMENT_BYTES};
		return Edit;
	}

	std::vector<size_t> FindMatches(std::string_view Text, std::string_view Needle)
	{
		std::vector<size_t> vMatches;
		if(!Needle.empty())
		{
			for(size_t Pos = Text.find(Needle); Pos != std::string_view::npos; Pos = Text.find(Needle, Pos + Needle.size()))
				vMatches.push_back(Pos);
		}
		return vMatches;
	}

	SEdit ReplaceMatches(std::string_view Text, SSelection Selection, std::string_view Needle, std::string_view Replacement, bool All)
	{
		const auto vMatches = FindMatches(Text, Needle);
		if(vMatches.empty())
			return {std::string(Text), Selection};
		const size_t Count = All ? vMatches.size() : 1;
		const size_t Size = Text.size() - Count * Needle.size() + Count * Replacement.size();
		if(Size > MAX_DOCUMENT_BYTES)
			return {std::string(Text), Selection, Size - MAX_DOCUMENT_BYTES};

		auto It = std::lower_bound(vMatches.begin(), vMatches.end(), Selection.Start());
		if(All)
			It = vMatches.begin();
		else if(It == vMatches.end())
			return {std::string(Text), Selection};
		std::string Result;
		Result.reserve(Size);
		size_t From = 0;
		for(size_t Index = 0; Index < Count; ++Index, ++It)
		{
			Result.append(Text.substr(From, *It - From));
			Result.append(Replacement);
			From = *It + Needle.size();
		}
		Result.append(Text.substr(From));
		if(All)
			return {std::move(Result), {vMatches.front(), vMatches.front() + Replacement.size()}};
		const size_t After = From - Needle.size() + Replacement.size();
		// 单次替换只向后定位，不能回绕到刚插入的匹配。
		const size_t Match = Result.find(Needle, After);
		const SSelection Next = Match == std::string::npos ? SSelection{After, After} : SSelection{Match, Match + Needle.size()};
		return {std::move(Result), Next};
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
		rColumn = CharacterCount(Text.substr(LineStart, Offset - LineStart)) + 1;
	}

	std::string BuildDocument(const std::string_view KeyName, const std::string_view Command)
	{
		if(Command.empty())
			return "unbind " + std::string(KeyName) + "\n";
		return qm_bind_editor::BindCommand(KeyName, Command) + "\n";
	}

	std::optional<SCfgTextEdit> ApplyQuotePair(const std::string_view Text, const size_t Cursor,
		const size_t SelectionStart, const size_t SelectionEnd, const size_t Capacity)
	{
		const size_t At = std::min(Cursor, Text.size());
		if(SelectionStart != SelectionEnd)
			return std::nullopt;
		if(At < Text.size() && Text[At] == '"')
		{
			// 光标已经在自动补出的右引号前，再按一次引号只跨过它。
			return SCfgTextEdit{std::string(Text), At + 1};
		}
		size_t Backslashes = 0;
		for(size_t Pos = At; Pos > 0 && Text[Pos - 1] == '\\'; --Pos)
			++Backslashes;
		const bool Escaped = Backslashes % 2 == 1;
		if(Text.size() + (Escaped ? 1 : 2) >= Capacity)
			return std::nullopt;
		std::string Result(Text);
		Result.insert(At, Escaped ? "\"" : "\"\"");
		return SCfgTextEdit{std::move(Result), At + 1};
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

	std::string BuildCfgPath(const std::string_view Name, const std::string_view Folder)
	{
		std::string_view Stem = Name;
		// 允许直接传「qm_bind/x.cfg」：只取文件名部分，目录一律由本层给。
		const size_t Slash = Stem.find_last_of("/\\");
		if(Slash != std::string_view::npos)
			Stem = Stem.substr(Slash + 1);
		const std::string FileName = SanitizeCfgFileName(Stem);
		if(FileName.empty() || !IsOwnedCfgFolder(Folder))
			return {};
		return std::string(Folder) + "/" + FileName;
	}

	bool IsOwnedCfgPath(const std::string_view Path)
	{
		const size_t Slash = Path.rfind('/');
		if(Slash == std::string_view::npos || !IsOwnedCfgFolder(Path.substr(0, Slash)))
			return false;
		const std::string_view Leaf = Path.substr(Slash + 1);
		return Leaf.size() > 4 && Leaf.ends_with(".cfg") && ValidPathComponent(Leaf);
	}

	std::vector<SCfgTreeEntry> ScanCfgTree(const std::string_view CfgFolderPath)
	{
		std::vector<SCfgTreeEntry> vTree;
		const auto Root = fs_path_from_utf8(CfgFolderPath);
		std::error_code Error;
		if(std::filesystem::is_directory(std::filesystem::symlink_status(Root, Error)))
			ScanCfgFolder(Root, CFG_FOLDER, 1, vTree);
		return vTree;
	}

	std::string ExecRefCfgPath(const std::string_view RefPath)
	{
		if(RefPath.find_first_of("/\\") != std::string_view::npos)
			return IsOwnedCfgPath(RefPath) ? std::string(RefPath) : std::string();

		const std::string Path = std::string(CFG_FOLDER) + "/" + std::string(RefPath);
		return IsOwnedCfgPath(Path) ? Path : std::string();
	}

	bool ExecRefPointsToPath(const std::string_view RefPath, const std::string_view OwnedPath)
	{
		const std::string Target = ExecRefCfgPath(RefPath);
		return !Target.empty() && EqualsNoCase(Target, OwnedPath);
	}

	std::string ExecCommandForPath(const std::string_view Path)
	{
		if(!IsOwnedCfgPath(Path))
			return {};
		if(Path.find_first_of(" #;") != std::string_view::npos)
			return "exec \"" + std::string(Path) + "\"";
		return "exec " + std::string(Path);
	}

	float RowStepFor(const float FontSize, const float LineSpacing, const float PixelScale)
	{
		// 与 text.cpp 的 ActualSize / AlignedLineSpacing 同一函数、同一顺序：
		// 先乘像素比例，再 round_truncate（截断），最后除以像素比例换回 UI 单位。
		const float Scale = PixelScale > 0.0f && std::isfinite(PixelScale) ? PixelScale : 1.0f;
		const int ActualSize = std::max(1, round_truncate(FontSize * Scale));
		const int ActualSpacing = round_truncate(LineSpacing * Scale);
		const float Step = static_cast<float>(ActualSize + ActualSpacing) / Scale;
		// 截断取整在像素比 < 1 时会把步进压到字号以下（10 × 0.75 截断成 7）。
		// 行距缩到字号以内会让相邻行互相压住、行号被上一行覆盖，所以下限锁在字号。
		const float Minimum = FontSize + std::max(0.0f, LineSpacing) * 0.5f;
		return std::max(Step > 0.0f ? Step : FontSize + LineSpacing, Minimum);
	}

	float LineHeightFor(const float FontSize, const float PixelScale)
	{
		// TextRender 用 AlignedFontSize 绘制单行字框，行距只推进下一行。
		const float Scale = PixelScale > 0.0f && std::isfinite(PixelScale) ? PixelScale : 1.0f;
		return static_cast<float>(std::max(1, round_truncate(FontSize * Scale))) / Scale;
	}

	float RowContentInsetFor(const float RowStep, const float LineHeight, const float VisualTop, const float VisualBottom)
	{
		const float Step = std::max(0.0f, RowStep);
		const float Height = std::max(0.0f, LineHeight);
		const float Fallback = std::max(0.0f, (Step - Height) * 0.5f);
		if(!std::isfinite(VisualTop) || !std::isfinite(VisualBottom) || VisualBottom <= VisualTop)
			return Fallback;
		// 字框起点 + 墨迹中心 = 行中心，行号和正文才会围绕同一条视觉中线。
		const float Inset = Step * 0.5f - (VisualTop + VisualBottom) * 0.5f;
		return std::clamp(Inset, 0.0f, std::max(0.0f, Step - Height));
	}

	float RowTopFor(const float FirstRowTopY, const float ScrollOffsetY, const int RowIndex, const float RowStep)
	{
		return FirstRowTopY - ScrollOffsetY + static_cast<float>(RowIndex) * RowStep;
	}

	std::vector<SExecRef> CollectExecRefs(const std::string_view Text)
	{
		std::vector<SExecRef> vRefs;
		ForEachLine(Text, [&](std::string_view Raw, size_t Line) {
			auto Syntax = QmConsoleSyntax::Analyze(Raw, std::nullopt, {}, QmConsoleSyntax::EDomain::LOCAL, false);
			if(!Syntax.m_vDiagnostics.empty())
				return;
			for(auto &Token : Syntax.m_vTokens)
			{
				if(!Token.m_ExecPath)
					continue;
				if(Token.m_Kind != QmConsoleSyntax::EToken::STRING)
					Token.m_Value.erase(Token.m_Value.find_last_not_of(" \t\r") + 1);
				if(!Token.m_Value.empty())
					vRefs.push_back({Line, std::move(Token.m_Value), Token.m_NestingDepth > 0});
			}
		});
		return vRefs;
	}

	bool ReferencesCfgPath(const std::string_view Text, const std::string_view OwnedPath)
	{
		if(OwnedPath.empty())
			return false;
		for(const SExecRef &Ref : CollectExecRefs(Text))
		{
			if(ExecRefPointsToPath(Ref.m_Path, OwnedPath))
				return true;
		}
		return false;
	}

	bool ExecsItself(const std::string_view Text, const std::string_view OwnPath)
	{
		if(OwnPath.empty())
			return false;
		for(const SExecRef &Ref : CollectExecRefs(Text))
		{
			if(!Ref.m_Deferred && ExecRefPointsToPath(Ref.m_Path, OwnPath))
				return true;
		}
		return false;
	}

	QmConsoleSyntax::SCompletion CompletionAt(std::string_view Text, size_t Cursor, const QmConsoleSyntax::SSources &Sources)
	{
		Cursor = std::min(Cursor, Text.size());
		const size_t PreviousNewline = Cursor > 0 ? Text.rfind('\n', Cursor - 1) : std::string_view::npos;
		const size_t Start = PreviousNewline == std::string_view::npos ? 0 : PreviousNewline + 1;
		const auto Line = Text.substr(Start, Text.find('\n', Cursor) - Start);
		auto Completion = QmConsoleSyntax::Analyze(Line, Cursor - Start, Sources).m_Completion;
		Completion.m_Replace.m_RawStart += Start;
		Completion.m_Replace.m_RawEnd += Start;
		return Completion;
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
			else if(EqualsNoCase(Prefix, "gui"))
				Bit = KeyModifier::GUI;
			if(Bit < 0)
				return {};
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
