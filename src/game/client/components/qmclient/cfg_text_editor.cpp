#include <base/fs_path.h>
#include <base/system.h>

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
				const std::string Path = RelativePath + "/" + Name;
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
		auto Collect = [&vRefs](const std::string_view Raw, const size_t LineNumber) {
			size_t Begin = 0;
			while(Begin < Raw.size() && IsSpace(Raw[Begin]))
				++Begin;
			if(Begin >= Raw.size() || Raw[Begin] == '#')
				return;
			const STokenList Tokens = Tokenize(Raw.substr(Begin));
			// 引号没闭合的行控制台不会执行，这里也就不算一条引用。
			if(Tokens.m_UnterminatedQuote)
				return;
			// exec 可以出现在行首（exec x.cfg），也可以写在 bind 的引号里
			// （bind h "exec x.cfg" 在切词后是一个整 token「exec x.cfg」）：
			// 两种写法都会把另一个 cfg 拉进来，所以两种都要认。
			for(size_t Index = 0; Index < Tokens.m_vTokens.size(); ++Index)
			{
				const std::string &Token = Tokens.m_vTokens[Index];
				if(EqualsNoCase(Token, "exec"))
				{
					if(Index + 1 < Tokens.m_vTokens.size() && !Tokens.m_vTokens[Index + 1].empty())
						vRefs.push_back({LineNumber, Tokens.m_vTokens[Index + 1]});
					continue;
				}
				const size_t Space = Token.find(' ');
				if(Space == std::string::npos || !EqualsNoCase(std::string_view(Token).substr(0, Space), "exec"))
					continue;
				size_t PathBegin = Space;
				while(PathBegin < Token.size() && Token[PathBegin] == ' ')
					++PathBegin;
				if(PathBegin == Token.size())
					continue;
				if(Token[PathBegin] == '"')
				{
					const STokenList Nested = Tokenize(std::string_view(Token).substr(PathBegin));
					if(!Nested.m_UnterminatedQuote && !Nested.m_vTokens.empty())
						vRefs.push_back({LineNumber, Nested.m_vTokens.front()});
				}
				else
					vRefs.push_back({LineNumber, Token.substr(PathBegin)});
			}
		};
		ForEachLine(Text, Collect);
		return vRefs;
	}

	bool ExecsItself(const std::string_view Text, const std::string_view OwnPath)
	{
		if(OwnPath.empty())
			return false;
		for(const SExecRef &Ref : CollectExecRefs(Text))
		{
			if(EqualsNoCase(ExecRefCfgPath(Ref.m_Path), OwnPath))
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
		// 文本渲染器的字符序号按「实际渲染出的字形」计，换行不占序号；
		// 这里按同一口径累加，多字节注释才不会让后续行的着色整体后移。
		size_t Glyph = 0;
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
				vSpans.push_back({StringStart, Glyph - StringStart, ESyntaxKind::STRING});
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
				++Glyph;
				continue;
			}
			if(Byte == ' ' || Byte == '\t')
			{
				++Glyph;
				++pCursor;
				continue;
			}
			if(Byte == '#')
			{
				CloseString();
				InComment = true;
				const size_t Start = Glyph;
				for(; pCursor < pEnd && *pCursor != '\n' && *pCursor != '\r';)
				{
					if(static_cast<unsigned char>(*pCursor) >= 0x80)
						str_utf8_decode(&pCursor);
					else
						++pCursor;
					++Glyph;
				}
				vSpans.push_back({Start, Glyph - Start, ESyntaxKind::COMMENT});
				continue;
			}
			if(Byte == '"')
			{
				if(InQuotes)
				{
					// 先吃掉收尾引号再收口：两侧引号与正文同色，边界不会露出一个默认色字符。
					++Glyph;
					++pCursor;
					CloseString();
				}
				else
				{
					InQuotes = true;
					StringStart = Glyph;
					++Glyph;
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
				++Glyph;
				continue;
			}
			if(IsCfgWordChar(Byte))
			{
				const size_t Start = Glyph;
				const char *pWordStart = pCursor;
				while(pCursor < pEnd)
				{
					const unsigned char Inner = static_cast<unsigned char>(*pCursor);
					if(Inner == '\n' || Inner == '\r' || Inner == ' ' || Inner == '\t' || Inner == '#' || Inner == '"' || !IsCfgWordChar(Inner))
						break;
					++Glyph;
					++pCursor;
				}
				const std::string_view Word(pWordStart, static_cast<size_t>(pCursor - pWordStart));
				++LineWordIndex;
				if(LineWordIndex == 1)
				{
					LineIsBind = EqualsNoCase(Word, "bind") || EqualsNoCase(Word, "unbind");
					LineIsExec = EqualsNoCase(Word, "exec");
					vSpans.push_back({Start, Word.size(), ESyntaxKind::KEYWORD});
				}
				else if(LineWordIndex == 2)
				{
					if(LineIsBind)
						vSpans.push_back({Start, Word.size(), ESyntaxKind::KEY});
					else if(LineIsExec || EndsWithCfg(Word))
						vSpans.push_back({Start, Word.size(), ESyntaxKind::PATH});
				}
				else if(EndsWithCfg(Word))
				{
					vSpans.push_back({Start, Word.size(), ESyntaxKind::PATH});
				}
				continue;
			}
			// 标点、转义等其余字节原样跳过：只影响序号，不着色。
			if(Byte >= 0x80)
				str_utf8_decode(&pCursor);
			else
				++pCursor;
			++Glyph;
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
