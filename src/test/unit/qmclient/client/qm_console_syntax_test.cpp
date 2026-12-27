#include <game/client/components/qmclient/console_syntax_ui.h>

#include <gtest/gtest.h>

namespace
{
	const auto Palette = QmConsoleAppearance::ResolvePalette(0, 96, {});

	std::vector<STextColorSplit> Colors(const char *pText)
	{
		std::vector<STextColorSplit> vResult;
		QmConsoleSyntaxUi::AppendColors(pText, Palette, vResult);
		return vResult;
	}
}

namespace
{
	QmConsoleSyntax::SSources SyntaxSources()
	{
		using namespace QmConsoleSyntax;
		SSources Sources;
		Sources.m_FindCommand = [](EDomain Domain, std::string_view Name) -> std::optional<SCommand> {
			if(Domain == EDomain::REMOTE)
			{
				if(Name == "sv_map")
					return SCommand{"sv_map", "?r", "", {}};
				return std::nullopt;
			}
			if(Name == "bind")
				return SCommand{"bind", "s[key] ?r[command]", "", {}};
			if(Name == "rcon" || Name == "echo" || Name == "say")
				return SCommand{std::string(Name), "r[text]", "", {}};
			if(Name == "+jump" || Name == "+fire")
				return SCommand{std::string(Name), "", "", {}};
			if(Name == "toggle" || Name == "+toggle")
				return SCommand{std::string(Name), "s[config] s[first] s[second]", "", {}};
			if(Name == "cl_show_fps" || Name == "old_fps")
				return SCommand{"cl_show_fps", "?i", "", {EConfig::INT, 0, 1}};
			if(Name == "types")
				return SCommand{"types", "i[int] f[float] c[color] v[target] s['first'|'second']", "", {}};
			return std::nullopt;
		};
		Sources.m_IsValidKey = [](std::string_view Name) {
			return Name == "k" || Name == "j" || Name == "ctrl+alt+k" || Name == "mouse1" || Name == "mouse5";
		};
		Sources.m_FindConfig = [](EDomain, std::string_view Name) {
			return Name == "cl_show_fps" || Name == "cl_dummy_hammer" ? SConfig{EConfig::INT, 0, 1} : SConfig{};
		};
		Sources.m_List = [](EDomain Domain, ESource Source, auto &vNames) {
			if(Source == ESource::COMMAND)
				vNames = Domain == EDomain::LOCAL ? std::vector<std::string>{"cl_show_fps", "bind", "+jump", "say", "echo"} : std::vector<std::string>{"sv_map"};
			else if(Source == ESource::SETTING)
				vNames = {"cl_show_fps", "cl_dummy_hammer"};
		};
		return Sources;
	}
}

TEST(QmConsoleSyntax, UnknownCommandsMapToOriginalBytesAtEveryNestingLevel)
{
	using namespace QmConsoleSyntax;
	for(const std::string_view Text : {"badcmd", "bind k badcmd", "bind k \"badcmd; +jump\"",
		    "echo 中文; bind k \"bind j \\\"badcmd\\\"\"", "mc;bind k badcmd"})
	{
		SCOPED_TRACE(Text);
		const auto Result = Analyze(Text, std::nullopt, SyntaxSources());
		ASSERT_EQ(Result.m_vDiagnostics.size(), 1u);
		const auto &Diagnostic = Result.m_vDiagnostics.front();
		EXPECT_EQ(Diagnostic.m_Issue, EIssue::UNKNOWN_COMMAND);
		EXPECT_EQ(Diagnostic.m_Range.m_RawStart, Text.find("badcmd"));
		EXPECT_EQ(Diagnostic.m_Range.m_RawEnd, Text.find("badcmd") + 6);
	}
}

TEST(QmConsoleSyntax, IncompleteTokenIsDeferredOnlyWhileItHasACandidate)
{
	using namespace QmConsoleSyntax;
	const auto Sources = SyntaxSources();
	const std::string_view Partial = "bind k cl_sh";
	EXPECT_TRUE(Analyze(Partial, Partial.size(), Sources).m_vDiagnostics.empty());
	const auto Finished = Analyze("bind k cl_sh ", 13, Sources);
	ASSERT_EQ(Finished.m_vDiagnostics.size(), 1u);
	EXPECT_EQ(Finished.m_vDiagnostics[0].m_Issue, EIssue::UNKNOWN_COMMAND);
	const auto NoMatch = Analyze("bind k cl_zzz", 13, Sources);
	ASSERT_EQ(NoMatch.m_vDiagnostics.size(), 1u);
	EXPECT_EQ(NoMatch.m_vDiagnostics[0].m_Issue, EIssue::UNKNOWN_COMMAND);
	const auto Closed = Analyze("bind k \"cl_sh\"", 14, Sources);
	ASSERT_EQ(Closed.m_vDiagnostics.size(), 1u);
	EXPECT_EQ(Closed.m_vDiagnostics[0].m_Issue, EIssue::UNKNOWN_COMMAND);
}

TEST(QmConsoleSyntax, UsesCommandMetadataForTypedArgumentsAndConfigRanges)
{
	using namespace QmConsoleSyntax;
	const auto Sources = SyntaxSources();
	const std::pair<std::string_view, EIssue> aCases[] = {
		{"bind escape +jump", EIssue::INVALID_KEY},
		{"bind meta+k +jump", EIssue::INVALID_KEY},
		{"toggle missing 0 1", EIssue::UNKNOWN_CONFIG},
		{"cl_show_fps 2", EIssue::OUT_OF_RANGE},
		{"toggle cl_show_fps 0 2", EIssue::OUT_OF_RANGE},
		{"types .2 2 red 0 first", EIssue::INVALID_INTEGER},
		{"types 1 q red 0 first", EIssue::INVALID_FLOAT},
		{"types 1 .2 purple 0 first", EIssue::INVALID_COLOR},
		{"types 1 .2 red -1 first", EIssue::INVALID_VICTIM},
		{"types 1 .2 red 0 third", EIssue::INVALID_LITERAL},
		{"types 1 .2 red 0", EIssue::MISSING_ARGUMENT},
		{"echo \"not closed", EIssue::UNTERMINATED_QUOTE},
	};
	for(const auto &[Text, Expected] : aCases)
	{
		SCOPED_TRACE(Text);
		const auto Result = Analyze(Text, std::nullopt, Sources);
		ASSERT_EQ(Result.m_vDiagnostics.size(), 1u);
		EXPECT_EQ(Result.m_vDiagnostics.front().m_Issue, Expected);
	}
	EXPECT_TRUE(Analyze("bind ctrl+alt+k +jump", {}, Sources).m_vDiagnostics.empty());
	EXPECT_TRUE(Analyze("old_fps 1", {}, Sources).m_vDiagnostics.empty());
	EXPECT_TRUE(Analyze("types 1 .2 $ff0011 all second extra", {}, Sources).m_vDiagnostics.empty());
}

TEST(QmConsoleSyntax, FreeTextAndCommentsDoNotBecomeCommands)
{
	using namespace QmConsoleSyntax;
	const auto Result = Analyze("mc;say \"badcmd; foo\\\\\"; echo abc# foo", {}, SyntaxSources());
	EXPECT_TRUE(Result.m_vDiagnostics.empty());
}

TEST(QmConsoleSyntax, BindKeyStaysAvailableWhileCompletingTheCommand)
{
	using namespace QmConsoleSyntax;
	const auto Sources = SyntaxSources();
	for(const std::string_view Text : {"bind ctrl+alt+k", "bind ctrl+alt+k ", "bind \"ctrl+alt+k\" +ju", "bind ctrl+alt+k \"+jump; +fire\""})
	{
		SCOPED_TRACE(Text);
		const auto Result = Analyze(Text, Text.size(), Sources);
		EXPECT_EQ(Result.m_BindKey, "ctrl+alt+k");
		EXPECT_TRUE(Result.m_vDiagnostics.empty());
	}
	const std::string_view Partial = "bind k +ju";
	const auto Result = Analyze(Partial, Partial.size(), Sources);
	EXPECT_EQ(Result.m_BindKey, "k");
	ASSERT_FALSE(Result.m_Completion.m_vCandidates.empty());
	EXPECT_EQ(Result.m_Completion.m_vCandidates.front(), "+jump");
}

TEST(QmConsoleSyntax, BindKeyFollowsTheLocalStatementAtTheCursor)
{
	using namespace QmConsoleSyntax;
	const std::string_view Text = R"(mc;echo 中文; BIND "mouse5" "bind j +jump; +fire"; bind k +jump # bind j)";
	EXPECT_TRUE(Analyze(Text, Text.find("中文")).m_BindKey.empty());
	EXPECT_EQ(Analyze(Text, Text.find("mouse5")).m_BindKey, "mouse5");
	EXPECT_EQ(Analyze(Text, Text.find("bind j")).m_BindKey, "mouse5");
	EXPECT_EQ(Analyze(Text, Text.rfind("+jump")).m_BindKey, "k");
	EXPECT_TRUE(Analyze(Text, Text.size()).m_BindKey.empty());
	EXPECT_TRUE(Analyze(Text).m_BindKey.empty());
}

TEST(QmConsoleSyntax, BindHintDoesNotTargetRemoteCommandsOrUnrelatedKeyArguments)
{
	using namespace QmConsoleSyntax;
	for(const std::string_view Text : {"bind ", "bind \"k", "binds k", "unbind k", "rcon bind k +jump", "echo \"bind k +jump\"", "bind k +jump; "})
	{
		SCOPED_TRACE(Text);
		EXPECT_TRUE(Analyze(Text, Text.size()).m_BindKey.empty());
	}
	const std::string_view Remote = "bind k +jump";
	EXPECT_TRUE(Analyze(Remote, Remote.size(), {}, EDomain::REMOTE).m_BindKey.empty());
}

TEST(QmConsoleSyntax, RemoteCommandChecksWaitForTheRemoteTable)
{
	using namespace QmConsoleSyntax;
	auto Sources = SyntaxSources();
	EXPECT_TRUE(Analyze("rcon badcmd", {}, Sources).m_vDiagnostics.empty());
	EXPECT_TRUE(Analyze("badcmd", {}, Sources, EDomain::REMOTE).m_vDiagnostics.empty());
	const auto Quote = Analyze("badcmd \"abc", {}, Sources, EDomain::REMOTE);
	ASSERT_EQ(Quote.m_vDiagnostics.size(), 1u);
	EXPECT_EQ(Quote.m_vDiagnostics.front().m_Issue, EIssue::UNTERMINATED_QUOTE);
	Sources.m_RemoteReady = true;
	EXPECT_TRUE(Analyze("rcon sv_map", {}, Sources).m_vDiagnostics.empty());
	const auto Unknown = Analyze("rcon badcmd", {}, Sources);
	ASSERT_EQ(Unknown.m_vDiagnostics.size(), 1u);
	EXPECT_EQ(Unknown.m_vDiagnostics.front().m_Issue, EIssue::UNKNOWN_COMMAND);
	EXPECT_EQ(Unknown.m_vDiagnostics.front().m_Range.m_RawStart, 5u);
}

TEST(QmConsoleSyntax, SpellingSuggestionUsesTheNearestAvailableCommand)
{
	using namespace QmConsoleSyntax;
	const auto Result = Analyze("cl_shwo_fps", {}, SyntaxSources());
	ASSERT_EQ(Result.m_vDiagnostics.size(), 1u);
	EXPECT_EQ(Result.m_vDiagnostics.front().m_Suggestion, "cl_show_fps");
}

TEST(QmConsoleSyntax, EscapedNestedArgumentsOwnTheirQuotesAndTheBytesBetweenThem)
{
	using namespace QmConsoleSyntax;
	const std::string_view Text = R"(bind mouse5 "echo 鼠标前侧键开启df;bind mouse1 \"+fire; +toggle cl_dummy_hammer 1 0\"")";
	const auto Result = Analyze(Text, {}, SyntaxSources());
	ASSERT_TRUE(Result.m_vDiagnostics.empty());
	const auto &vTokens = Result.m_vTokens;
	const auto FindToken = [&](size_t Start, size_t End) {
		return std::find_if(vTokens.begin(), vTokens.end(), [&](const SToken &Token) {
			return Token.m_Range.m_RawStart == Start && Token.m_Range.m_RawEnd == End;
		});
	};
	const auto Outer = FindToken(Text.find('"'), Text.size());
	ASSERT_NE(Outer, vTokens.end());
	EXPECT_EQ(Outer->m_NestingDepth, 1);
	EXPECT_EQ(Outer->m_QuoteDepth, 0);
	const auto Inner = FindToken(Text.find("\\\""), Text.size() - 1);
	ASSERT_NE(Inner, vTokens.end());
	EXPECT_EQ(Inner->m_NestingDepth, 2);
	EXPECT_EQ(Inner->m_QuoteDepth, 1);
	const auto Fire = FindToken(Text.find("+fire"), Text.find("+fire") + 5);
	ASSERT_NE(Fire, vTokens.end());
	EXPECT_EQ(Fire->m_NestingDepth, 2);
	EXPECT_EQ(Fire->m_QuoteDepth, 2);
}

TEST(QmConsoleSyntax, BareBindPayloadCountsAsANestingLevel)
{
	using namespace QmConsoleSyntax;
	const auto Result = Analyze("bind k +jump", {}, SyntaxSources());
	ASSERT_TRUE(Result.m_vDiagnostics.empty());
	ASSERT_FALSE(Result.m_vTokens.empty());
	const auto &Token = Result.m_vTokens.back();
	EXPECT_EQ(Token.m_Value, "+jump");
	EXPECT_EQ(Token.m_NestingDepth, 1);
	EXPECT_EQ(Token.m_QuoteDepth, 0);
}

TEST(QmConsoleSyntax, UnclosedQuotesMarkOnlyTheirEncodedOpenersWhileTheSettingIsBeingTyped)
{
	using namespace QmConsoleSyntax;
	const std::string_view Text = R"(bind mouse5 "echo 鼠标前侧键开启df;bind mouse1 \"+fire; +toggle cl_du)";
	const auto Result = Analyze(Text, Text.size(), SyntaxSources());
	ASSERT_EQ(Result.m_vDiagnostics.size(), 2u);
	const size_t Outer = Text.find('"');
	const size_t Inner = Text.find("\\\"");
	EXPECT_EQ(Result.m_vDiagnostics[0].m_Issue, EIssue::UNTERMINATED_QUOTE);
	EXPECT_EQ(Result.m_vDiagnostics[0].m_Range.m_RawStart, Outer);
	EXPECT_EQ(Result.m_vDiagnostics[0].m_Range.m_RawEnd, Outer + 1);
	EXPECT_EQ(Result.m_vDiagnostics[1].m_Issue, EIssue::UNTERMINATED_QUOTE);
	EXPECT_EQ(Result.m_vDiagnostics[1].m_Range.m_RawStart, Inner);
	EXPECT_EQ(Result.m_vDiagnostics[1].m_Range.m_RawEnd, Inner + 2);
}

TEST(QmConsoleSyntax, ThirdUnclosedQuoteMapsBackToAllFourBytesOfItsEscapedOpener)
{
	using namespace QmConsoleSyntax;
	const std::string_view Text = R"(bind k "bind j \"bind k \\\"+jump)";
	const auto Result = Analyze(Text, Text.size(), SyntaxSources());
	ASSERT_EQ(Result.m_vDiagnostics.size(), 3u);
	const auto &Issue = Result.m_vDiagnostics.back();
	const size_t Jump = Text.find("+jump");
	EXPECT_EQ(Issue.m_Issue, EIssue::UNTERMINATED_QUOTE);
	EXPECT_EQ(Issue.m_Range.m_RawStart, Jump - 4);
	EXPECT_EQ(Issue.m_Range.m_RawEnd, Jump);
}

TEST(QmConsoleSyntax, CommandParametersNumbersAndStringsHaveDistinctColors)
{
	const auto vColors = Colors("echo player -42 \"hello world\"");
	ASSERT_EQ(vColors.size(), 4u);
	EXPECT_EQ(vColors[0].m_Color, Palette.m_aColors[QmConsoleAppearance::COMMAND]);
	EXPECT_EQ(vColors[1].m_Color, Palette.m_aColors[QmConsoleAppearance::PARAMETER]);
	EXPECT_EQ(vColors[2].m_Color, Palette.m_aColors[QmConsoleAppearance::NUMBER]);
	EXPECT_EQ(vColors[3].m_Color, Palette.m_aColors[QmConsoleAppearance::STRING]);
	EXPECT_EQ(vColors[3].m_CharIndex, 16);
	EXPECT_EQ(vColors[3].m_Length, 13);
}

TEST(QmConsoleSyntax, SemicolonStartsANewCommandOutsideQuotedStrings)
{
	const auto vColors = Colors("echo \"a;b#c\"; quit");
	ASSERT_EQ(vColors.size(), 4u);
	EXPECT_EQ(vColors[1].m_Length, 7);
	EXPECT_EQ(vColors[1].m_Color, Palette.m_aColors[QmConsoleAppearance::STRING]);
	EXPECT_EQ(vColors[3].m_Color, Palette.m_aColors[QmConsoleAppearance::COMMAND]);
}

TEST(QmConsoleSyntax, EscapedQuotesDoNotEndAString)
{
	const auto vColors = Colors("echo \"a\\\";b\" 7");
	ASSERT_EQ(vColors.size(), 3u);
	EXPECT_EQ(vColors[1].m_Length, 7);
	EXPECT_EQ(vColors[2].m_Color, Palette.m_aColors[QmConsoleAppearance::NUMBER]);
}

TEST(QmConsoleSyntax, UnfinishedStringStaysColoredWhileTyping)
{
	const auto vColors = Colors("echo \"unterminated;");
	ASSERT_EQ(vColors.size(), 2u);
	EXPECT_EQ(vColors[1].m_Length, 14);
	EXPECT_EQ(vColors[1].m_Color, Palette.m_aColors[QmConsoleAppearance::STRING]);
}

TEST(QmConsoleSyntax, CommentStopsCommandHighlighting)
{
	const auto vColors = Colors("echo 1 # quit; echo 2");
	ASSERT_EQ(vColors.size(), 3u);
	EXPECT_EQ(vColors[2].m_CharIndex, 7);
	EXPECT_EQ(vColors[2].m_Color, Palette.m_MutedText);
}

TEST(QmConsoleSyntax, Utf8AndEchoPrefixUseByteOffsets)
{
	std::vector<STextColorSplit> vColors{{0, 2, Palette.m_MutedText}};
	QmConsoleSyntaxUi::AppendColors("echo 中文 2", Palette, vColors, 2);
	ASSERT_EQ(vColors.size(), 4u);
	EXPECT_EQ(vColors[0].m_Length, 2);
	EXPECT_EQ(vColors[2].m_CharIndex, 7);
	EXPECT_EQ(vColors[2].m_Length, 6);
	EXPECT_EQ(vColors[3].m_CharIndex, 14);
}

TEST(QmConsoleSyntax, NumericTokensRequireACompleteNumber)
{
	for(const char *pToken : {"0", "-12", "+.5", "12.", "-1.25e+3"})
	{
		SCOPED_TRACE(pToken);
		EXPECT_TRUE(QmConsoleSyntax::IsNumber(pToken));
	}
	for(const char *pToken : {"", "+", ".", "12ms", "1e", "1e+", "127.0.0.1"})
	{
		SCOPED_TRACE(pToken);
		EXPECT_FALSE(QmConsoleSyntax::IsNumber(pToken));
	}
}

TEST(QmConsoleSyntax, EmptyOrWhitespaceInputProducesNoColorRanges)
{
	EXPECT_TRUE(Colors("").empty());
	EXPECT_TRUE(Colors(" \t ").empty());
}
