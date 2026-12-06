// CFG 文本编辑器纯逻辑：分行、bind 收集、校验与键名前缀解析。
#include <game/client/components/qmclient/cfg_text_editor.h>

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace qm_cfg_editor;

namespace
{
	// 只认 A / H / Space 三个名字，其余视为未知；前缀解析不依赖真实输入层。
	int FakeFindKey(const std::string_view Name)
	{
		if(Name == "a")
			return 1;
		if(Name == "h")
			return 2;
		if(Name == "space")
			return 3;
		return 0;
	}
} // namespace

TEST(QmCfgTextEditor, SplitsBlankCommentBindAndOtherLines)
{
	const std::vector<SLine> vLines = SplitLines(
		"\n"
		"# a comment\n"
		"bind a \"say hi\"\n"
		"unbind h\n"
		"echo not-a-bind\n");
	// 结尾换行之后还有一行空行：光标可以停在那里，行号也要显示它。
	ASSERT_EQ(vLines.size(), 6u);
	EXPECT_EQ(vLines[0].m_Kind, ELineKind::BLANK);
	EXPECT_EQ(vLines[1].m_Kind, ELineKind::COMMENT);
	EXPECT_EQ(vLines[2].m_Kind, ELineKind::BIND);
	EXPECT_EQ(vLines[2].m_KeyName, "a");
	EXPECT_EQ(vLines[2].m_Command, "say hi");
	EXPECT_EQ(vLines[3].m_Kind, ELineKind::UNBIND);
	EXPECT_EQ(vLines[3].m_KeyName, "h");
	EXPECT_EQ(vLines[4].m_Kind, ELineKind::OTHER);
	EXPECT_EQ(vLines[5].m_Kind, ELineKind::BLANK);
}

TEST(QmCfgTextEditor, KeepsSemicolonsInsideQuotesAndSplitsOutsideOnRequest)
{
	const std::vector<SLine> vLines = SplitLines("bind h \"toggle cl_dummy 0 1; echo done\"\n");
	ASSERT_EQ(vLines.size(), 2u);
	EXPECT_EQ(vLines[0].m_Command, "toggle cl_dummy 0 1; echo done");
	EXPECT_EQ(vLines[1].m_Kind, ELineKind::BLANK);
}

TEST(QmCfgTextEditor, UnterminatedQuoteIsReportedNotParsed)
{
	const std::vector<SBindRequest> vRequests = CollectBindRequests("bind a \"say hi\n");
	EXPECT_TRUE(vRequests.empty());
	std::vector<SIssueEntry> vIssues;
	CollectBindRequests("bind a \"say hi\n", &vIssues);
	ASSERT_EQ(vIssues.size(), 1u);
	EXPECT_EQ(vIssues.front().m_Issue, EIssue::UNTERMINATED_QUOTE);
	EXPECT_EQ(vIssues.front().m_Line, 1u);
}

TEST(QmCfgTextEditor, UnbindProducesAnEmptyCommandRequest)
{
	const std::vector<SBindRequest> vRequests = CollectBindRequests("unbind h\n");
	ASSERT_EQ(vRequests.size(), 1u);
	EXPECT_EQ(vRequests.front().m_KeyName, "h");
	EXPECT_TRUE(vRequests.front().m_Command.empty());
}

TEST(QmCfgTextEditor, ValidationFlagsLongLinesAndMissingKeys)
{
	std::string Text = "bind \n";
	Text += "echo " + std::string(MAX_LINE_BYTES, 'x') + "\n";
	const std::vector<SIssueEntry> vIssues = Validate(Text);
	ASSERT_GE(vIssues.size(), 2u);
	EXPECT_EQ(vIssues[0].m_Line, 1u);
	EXPECT_EQ(vIssues[0].m_Issue, EIssue::MISSING_KEY);
	EXPECT_EQ(vIssues[1].m_Line, 2u);
	EXPECT_EQ(vIssues[1].m_Issue, EIssue::LINE_TOO_LONG);
}

TEST(QmCfgTextEditor, ValidationFlagsUnknownKeysOnlyWhenLookupProvided)
{
	const std::string Text = "bind nope \"say hi\"\n";
	EXPECT_TRUE(Validate(Text).empty());
	const std::vector<SIssueEntry> vIssues = Validate(Text, [](const std::string_view Name) { return Name == "a"; });
	ASSERT_EQ(vIssues.size(), 1u);
	EXPECT_EQ(vIssues.front().m_Issue, EIssue::UNKNOWN_KEY);
}

TEST(QmCfgTextEditor, ValidationFlagsNestedBindsBeyondTheLimit)
{
	std::string Command = "echo leaf";
	// 每次包一层 bind，嵌套层数就是出现的 "bind " 次数。
	for(int Depth = 0; Depth < 8; ++Depth)
		Command = "bind h \"" + Command + "\"";
	const std::string Text = "bind a \"" + Command + "\"\n";
	const std::vector<SIssueEntry> vIssues = Validate(Text);
	ASSERT_FALSE(vIssues.empty());
	EXPECT_EQ(vIssues.front().m_Issue, EIssue::TOO_MANY_NESTING);
}

TEST(QmCfgTextEditor, CountLinesMatchesTheGutterRowCount)
{
	// 与 SplitLines 同口径：行号槽画几行，状态栏就报几行。
	EXPECT_EQ(CountLines(""), 1u);
	EXPECT_EQ(CountLines("echo a"), 1u);
	EXPECT_EQ(CountLines("echo a\n"), 2u);
	EXPECT_EQ(CountLines("echo a\necho b"), 2u);
	EXPECT_EQ(CountLines("\n\n"), 3u);
	EXPECT_EQ(CountLines("a\nb\n"), 3u);
}

TEST(QmCfgTextEditor, CaretLineColumnTracksNewlines)
{
	size_t Line = 0;
	size_t Column = 0;
	CaretLineColumn("bind a\nbind h", 11, Line, Column);
	EXPECT_EQ(Line, 2u);
	EXPECT_EQ(Column, 5u);
	CaretLineColumn("bind a\nbind h", 0, Line, Column);
	EXPECT_EQ(Line, 1u);
	EXPECT_EQ(Column, 1u);
}

TEST(QmCfgTextEditor, BuildDocumentRoundTripsThroughCollectBindRequests)
{
	const std::string Document = BuildDocument("h", "say \"hi\"");
	EXPECT_EQ(Document, "bind h \"say \\\"hi\\\"\"\n");
	const std::vector<SBindRequest> vRequests = CollectBindRequests(Document);
	ASSERT_EQ(vRequests.size(), 1u);
	EXPECT_EQ(vRequests.front().m_KeyName, "h");
	EXPECT_EQ(vRequests.front().m_Command, "say \"hi\"");
}

TEST(QmCfgTextEditor, BuildDocumentWritesUnbindForAnEmptyCommand)
{
	EXPECT_EQ(BuildDocument("h", ""), "unbind h\n");
}

TEST(QmCfgTextEditor, ParsesModifierPrefixesInDeclarationOrder)
{
	const SKeySlot Plain = ParseKeySlot("h", FakeFindKey);
	EXPECT_TRUE(Plain.Valid());
	EXPECT_EQ(Plain.m_Key, 2);
	EXPECT_EQ(Plain.m_ModifierMask, 0);

	const SKeySlot CtrlAlt = ParseKeySlot("Ctrl+Alt+h", FakeFindKey);
	EXPECT_TRUE(CtrlAlt.Valid());
	EXPECT_EQ(CtrlAlt.m_Key, 2);
	EXPECT_EQ(CtrlAlt.m_ModifierMask, (1 << 1) | (1 << 2));

	// Escape 不可绑定，与 CBinds::GetBindSlot 的收敛一致。
	EXPECT_FALSE(ParseKeySlot("Escape", FakeFindKey).Valid());
	EXPECT_FALSE(ParseKeySlot("unknown", FakeFindKey).Valid());
}

TEST(QmCfgTextEditor, UnknownPrefixIsTreatedAsPartOfTheKeyName)
{
	// 「foo+h」不是修饰键前缀：整段交给输入层，输入层不认识就判未知。
	EXPECT_FALSE(ParseKeySlot("foo+h", FakeFindKey).Valid());
	// 「space」里没有 '+'，仍按裸键名解析。
	EXPECT_EQ(ParseKeySlot("space", FakeFindKey).m_Key, 3);
}

TEST(QmCfgTextEditor, SanitizesFileNamesIntoTheOwnedFolder)
{
	EXPECT_EQ(SanitizeCfgFileName("Keys"), "keys.cfg");
	EXPECT_EQ(SanitizeCfgFileName("my keys.cfg"), "my-keys.cfg");
	EXPECT_EQ(SanitizeCfgFileName("  spaced  out  "), "spaced-out.cfg");
	EXPECT_EQ(SanitizeCfgFileName(""), "");
	EXPECT_EQ(SanitizeCfgFileName("///"), "");
	// 目录前缀只取文件名部分，目录一律由本层给。
	EXPECT_EQ(BuildCfgPath("qm_bind/keys.cfg"), "qm_bind/keys.cfg");
	EXPECT_EQ(BuildCfgPath("../../etc/passwd"), "qm_bind/passwd.cfg");
}

TEST(QmCfgTextEditor, OnlyOwnedCfgPathsAreAccepted)
{
	EXPECT_TRUE(IsOwnedCfgPath("qm_bind/keys.cfg"));
	EXPECT_FALSE(IsOwnedCfgPath("qm_bind/"));
	EXPECT_FALSE(IsOwnedCfgPath("qm_bind/a/b.cfg"));
	EXPECT_FALSE(IsOwnedCfgPath("qm_bind/keys.txt"));
	EXPECT_FALSE(IsOwnedCfgPath("../qm_bind/keys.cfg"));
	EXPECT_FALSE(IsOwnedCfgPath("C:/qm_bind/keys.cfg"));
	EXPECT_FALSE(IsOwnedCfgPath("/qm_bind/keys.cfg"));
	EXPECT_FALSE(IsOwnedCfgPath("qm_bind\\keys.cfg"));
	EXPECT_EQ(ExecCommandForPath("qm_bind/keys.cfg"), "exec qm_bind/keys.cfg");
	EXPECT_EQ(ExecCommandForPath("qm_bind/My Keys.CFG"), "exec \"qm_bind/My Keys.CFG\"");
	EXPECT_TRUE(ExecCommandForPath("elsewhere.cfg").empty());
}

TEST(QmCfgTextEditor, WordAtStopsAtSpacesAndQuotes)
{
	size_t Start = 0;
	EXPECT_EQ(WordAt("bind ctrl+h", 11, Start), "ctrl+h");
	EXPECT_EQ(Start, 5u);
	EXPECT_EQ(WordAt("bind \"cl_showhud 1\"", 16, Start), "cl_showhud");
	EXPECT_EQ(Start, 6u);
	EXPECT_EQ(WordAt("exec qm_bind/", 14, Start), "qm_bind/");
	EXPECT_EQ(Start, 5u);
	// 光标在词中间时只取到光标为止的前缀。
	EXPECT_EQ(WordAt("toggle cl_dummy", 13, Start), "cl_dum");
	// 光标停在引号外侧时不属于任何词，补全列表据此收起。
	EXPECT_EQ(WordAt("bind \"cl_showhud 1\"", 19, Start), "");
}

TEST(QmCfgTextEditor, CompletionMatchesPrefixCaseInsensitivelyAndReplacesTheWord)
{
	EXPECT_TRUE(MatchesCompletion("cl_showhud", "cl_sh"));
	EXPECT_TRUE(MatchesCompletion("CTRL", "ct"));
	EXPECT_FALSE(MatchesCompletion("cl_showhud", ""));
	EXPECT_FALSE(MatchesCompletion("cl_showhud", "showhud"));
	// 只替换光标处那个词，后面的内容原样保留。
	EXPECT_EQ(ApplyCompletion("bind cl_sh\nsay hi", 5, 10, "cl_showhud"), "bind cl_showhud\nsay hi");
}

TEST(QmCfgTextEditor, CollectsExecTargetsAndDetectsSelfExec)
{
	// exec 就是嵌套：一个文件可以把别的 cfg 拉进来，注释里的不算。
	const std::vector<SExecRef> vRefs = CollectExecRefs(
		"# exec qm_bind/commented.cfg\n"
		"bind h \"exec qm_bind/hammer.cfg\"\n"
		"exec \"qm_bind/extra.cfg\"  # trailing comment\n"
		"echo done\n");
	ASSERT_EQ(vRefs.size(), 2u);
	EXPECT_EQ(vRefs[0].m_Line, 2u);
	EXPECT_EQ(vRefs[0].m_Path, "qm_bind/hammer.cfg");
	EXPECT_EQ(vRefs[1].m_Line, 3u);
	EXPECT_EQ(vRefs[1].m_Path, "qm_bind/extra.cfg");

	// 引号没闭合的行控制台不执行，也就算不上一条嵌套。
	EXPECT_TRUE(CollectExecRefs("exec \"qm_bind/broken.cfg\n").empty());

	EXPECT_TRUE(ExecsItself("echo ok; exec qm_bind/keys.cfg\n", "qm_bind/keys.cfg"));
	EXPECT_FALSE(ExecsItself("exec keys.cfg\n", "qm_bind/keys.cfg"));
	EXPECT_FALSE(ExecsItself("exec other/keys.cfg\n", "qm_bind/keys.cfg"));
	EXPECT_FALSE(ExecsItself("echo \"exec qm_bind/keys.cfg\"\n", "qm_bind/keys.cfg"));
	EXPECT_FALSE(ExecsItself("bind h \"exec qm_bind/keys.cfg\"\n", "qm_bind/keys.cfg"));
	EXPECT_FALSE(ExecsItself("exec qm_bind/other.cfg\n", "qm_bind/keys.cfg"));
	EXPECT_FALSE(ExecsItself("exec keys.cfg\n", ""));
}

TEST(QmCfgTextEditor, ValidateChecksEveryCommandOnThePhysicalLine)
{
	const auto vIssues = Validate("# comment\nunbindall; bad_command; bind invalid \"say ; hi\"\n", [](std::string_view Key) { return Key != "invalid"; }, [](const char *pCommand) { return std::string_view(pCommand) != "bad_command"; });
	ASSERT_EQ(vIssues.size(), 2u);
	EXPECT_EQ(vIssues[0].m_Line, 2u);
	EXPECT_EQ(vIssues[0].m_Issue, EIssue::INVALID_COMMAND);
	EXPECT_EQ(vIssues[1].m_Line, 2u);
	EXPECT_EQ(vIssues[1].m_Issue, EIssue::UNKNOWN_KEY);
}

TEST(QmCfgTextEditor, BackslashDoesNotHideACommandAfterSemicolon)
{
	const auto vIssues = Validate(R"(echo \; unknown)", nullptr,
		[](const char *pCommand) { return std::string_view(pCommand) != "unknown"; });
	ASSERT_EQ(vIssues.size(), 1u);
	EXPECT_EQ(vIssues[0].m_Issue, EIssue::INVALID_COMMAND);
}

TEST(QmCfgTextEditor, SyntaxSpansCoverKeywordsKeysPathsAndComments)
{
	const std::string Text =
		"# 中文注释\r\n"
		"bind ctrl+h \"exec qm_bind/hammer.cfg\"\n"
		"say hello\n";

	const std::vector<SSyntaxSpan> vSpans = SyntaxSpans(Text);
	const auto Find = [&vSpans](const ESyntaxKind Kind) {
		for(const SSyntaxSpan &Span : vSpans)
			if(Span.m_Kind == Kind)
				return Span;
		return SSyntaxSpan{};
	};

	const SSyntaxSpan Comment = Find(ESyntaxKind::COMMENT);
	EXPECT_EQ(Comment.m_CharIndex, 0u);
	EXPECT_EQ(Text.substr(Comment.m_CharIndex, Comment.m_Length), "# 中文注释");

	const SSyntaxSpan Bind = Find(ESyntaxKind::KEYWORD);
	EXPECT_EQ(Bind.m_CharIndex, Text.find("bind"));
	EXPECT_EQ(Text.substr(Bind.m_CharIndex, Bind.m_Length), "bind");

	const SSyntaxSpan Key = Find(ESyntaxKind::KEY);
	EXPECT_EQ(Text.substr(Key.m_CharIndex, Key.m_Length), "ctrl+h");

	const SSyntaxSpan String = Find(ESyntaxKind::STRING);
	EXPECT_EQ(Text.substr(String.m_CharIndex, String.m_Length), "\"exec qm_bind/hammer.cfg\"");

	// 区间按出现顺序排列、互不重叠：底色只覆盖有语义的词。
	for(size_t Index = 1; Index < vSpans.size(); ++Index)
		EXPECT_LE(vSpans[Index - 1].m_CharIndex + vSpans[Index - 1].m_Length, vSpans[Index].m_CharIndex);

	// 注释行里的关键字不着色：整行只有一个注释区间。
	const std::vector<SSyntaxSpan> vOnlyComment = SyntaxSpans("# bind a \"b\"\n");
	ASSERT_EQ(vOnlyComment.size(), 1u);
	EXPECT_EQ(vOnlyComment[0].m_Kind, ESyntaxKind::COMMENT);
}

TEST(QmCfgTextEditor, QuotedHashAndEscapedQuotesStayInTheString)
{
	const std::string Text = R"(echo "中#\"文"; exec qm_bind/next.cfg # tail)";
	const auto vSpans = SyntaxSpans(Text);
	ASSERT_EQ(vSpans.size(), 5u);
	EXPECT_EQ(vSpans[1].m_Kind, ESyntaxKind::STRING);
	EXPECT_EQ(Text.substr(vSpans[1].m_CharIndex, vSpans[1].m_Length), R"("中#\"文")");
	EXPECT_EQ(vSpans[2].m_Kind, ESyntaxKind::KEYWORD);
	EXPECT_EQ(vSpans[4].m_Kind, ESyntaxKind::COMMENT);
}
TEST(QmCfgEditHistory, UndoRestoresSelectionAndRedoRestoresReplacement)
{
	qm_cfg_editor::CEditHistory History;
	History.Record("echo old\n", 0, 0, 0);
	History.Record("echo old\n", 8, 5, 8);
	History.Record("echo new\n", 8, 8, 8);
	const auto *pUndo = History.Step(false);
	ASSERT_NE(pUndo, nullptr);
	EXPECT_EQ(pUndo->m_Text, "echo old\n");
	EXPECT_EQ(pUndo->m_Cursor, 8u);
	EXPECT_EQ(pUndo->m_Start, 5u);
	EXPECT_EQ(pUndo->m_End, 8u);
	EXPECT_FALSE(History.CanStep(false));
	const auto *pRedo = History.Step(true);
	ASSERT_NE(pRedo, nullptr);
	EXPECT_EQ(pRedo->m_Text, "echo new\n");
	EXPECT_EQ(pRedo->m_Start, pRedo->m_End);
}

TEST(QmCfgEditHistory, EditingAfterUndoReplacesRedoBranch)
{
	qm_cfg_editor::CEditHistory History;
	History.Record("", 0, 0, 0);
	History.Record("# original", 10, 10, 10);
	ASSERT_NE(History.Step(false), nullptr);
	History.Record("", 0, 0, 0);
	EXPECT_TRUE(History.CanStep(true));
	History.Record("# replacement", 13, 13, 13);
	EXPECT_FALSE(History.CanStep(true));
	ASSERT_NE(History.Step(false), nullptr);
	const auto *pRedo = History.Step(true);
	ASSERT_NE(pRedo, nullptr);
	EXPECT_EQ(pRedo->m_Text, "# replacement");
}
