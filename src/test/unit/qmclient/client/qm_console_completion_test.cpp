#include <game/client/components/qmclient/console_completion.h>

#include <gtest/gtest.h>

using namespace QmConsoleSyntax;

namespace
{
	SSources CompletionSources()
	{
		SSources Sources;
		Sources.m_FindCommand = [](EDomain, std::string_view Name) -> std::optional<SCommand> {
			if(Name == "bind")
				return SCommand{"bind", "s[key] ?r[command]", "", {}};
			if(Name == "toggle" || Name == "+toggle_restore")
				return SCommand{std::string(Name), "s[setting] s[value]", "", {}};
			if(Name == "echo_config")
				return SCommand{"echo_config", "r[config]", "", {}};
			if(Name == "vote")
				return SCommand{"vote", "s['yes'|'no']", "", {}};
			if(Name == "exec")
				return SCommand{"exec", "r[file]", "", {}};
			return std::nullopt;
		};
		Sources.m_List = [](EDomain, ESource Source, auto &vValues) {
			if(Source == ESource::COMMAND)
				vValues = {"+jump", "+toggle_restore", "cl_show_fps", "cl_show_hud", "bind"};
			else if(Source == ESource::SETTING)
				vValues = {"cl_dummy"};
			else if(Source == ESource::KEY)
				vValues = {"mouse1", "escape"};
			else if(Source == ESource::CFG_FILE)
				vValues = {"qm_bind/a file.cfg"};
		};
		return Sources;
	}
}

TEST(QmConsoleCompletion, ReplacesOnlyTokenAtCursorAcrossStatementsAndNestedQuotes)
{
	const auto Sources = CompletionSources();
	const std::pair<std::string_view, std::string_view> aCases[] = {
		{"echo 1;   +ju|; echo 2", "echo 1;   +jump; echo 2"},
		{"  cl_sh| 1", "  cl_show_fps 1"},
		{"cl_sh|xxx 1", "cl_show_fps 1"},
		{"bind x +ju|", "bind x +jump"},
		{"bind x \"+ju|\"", "bind x \"+jump\""},
		{"bind x \"bind y \\\"+ju|\\\"\"", "bind x \"bind y \\\"+jump\\\"\""},
		{"bind x \"toggle cl_du|\"", "bind x \"toggle cl_dummy\""},
	};
	for(const auto &[Input, Expected] : aCases)
	{
		SCOPED_TRACE(Input);
		std::string Text(Input);
		const size_t Cursor = Text.find('|');
		Text.erase(Cursor, 1);
		const auto Context = Analyze(Text, Cursor, Sources).m_Completion;
		ASSERT_FALSE(Context.m_vCandidates.empty());
		const auto Edit = ApplyCompletion(Text, Context, Context.m_vCandidates.front(), Sources, 1024);
		ASSERT_TRUE(Edit);
		EXPECT_EQ(Edit->m_Text, Expected);
	}
}

TEST(QmConsoleCompletion, EchoConfigOffersSettingsWithoutMixingInCommands)
{
	const auto Sources = CompletionSources();
	for(const std::string_view Text : {"echo_config ", "echo_config cl_", "bind x \"echo_config cl_"})
	{
		SCOPED_TRACE(Text);
		const auto Context = Analyze(Text, Text.size(), Sources).m_Completion;
		EXPECT_EQ(Context.m_Source, ESource::SETTING);
		EXPECT_EQ(Context.m_vCandidates, (std::vector<std::string>{"cl_dummy"}));
	}
}

TEST(QmConsoleCompletion, UsesModifierEnumConfigAndFileSources)
{
	const auto Sources = CompletionSources();
	const std::pair<std::string_view, std::string_view> aCases[] = {
		{"bind ct", "bind ctrl+"},
		{"bind ctrl+m", "bind ctrl+mouse1 "},
		{"bind CTRL+m", "bind ctrl+mouse1 "},
		{"bind ctrl+sh", "bind ctrl+shift+"},
		{"vote y", "vote yes"},
		{"+toggle_restore cl_du", "+toggle_restore cl_dummy"},
		{"exec qm_bind/a", "exec \"qm_bind/a file.cfg\""},
		{"exec \"qm_bind/a\"", "exec \"qm_bind/a file.cfg\""},
	};
	for(const auto &[Text, Expected] : aCases)
	{
		SCOPED_TRACE(Text);
		const size_t Cursor = Text.ends_with('"') ? Text.size() - 1 : Text.size();
		const auto Context = Analyze(Text, Cursor, Sources).m_Completion;
		ASSERT_FALSE(Context.m_vCandidates.empty());
		const auto Edit = ApplyCompletion(Text, Context, Context.m_vCandidates.front(), Sources, 1024);
		ASSERT_TRUE(Edit);
		EXPECT_EQ(Edit->m_Text, Expected);
	}
}

TEST(QmConsoleCompletion, RanksExactPrefixBoundaryAndSubstring)
{
	std::vector<std::string> vCandidates{"aacons_font", "qm_console_font_size", "cons_font_face", "cons_font", "miss"};
	RankCandidates(vCandidates, "CONS_FONT");
	EXPECT_EQ(vCandidates, (std::vector<std::string>{"cons_font", "cons_font_face", "qm_console_font_size", "aacons_font"}));
	vCandidates = {"mycons_font", "qm_console_font_size", "cons_font_face", "cons"};
	RankCandidates(vCandidates, "cons");
	EXPECT_EQ(vCandidates, (std::vector<std::string>{"cons", "cons_font_face", "qm_console_font_size", "mycons_font"}));
}

TEST(QmConsoleCompletion, TabExtendsCommonPrefixThenCyclesInBothDirections)
{
	const auto Sources = CompletionSources();
	const std::string Text = "cl_sh 1";
	const auto Context = Analyze(Text, 5, Sources).m_Completion;
	CCompletionCycle Cycle;
	const auto Prefix = Cycle.Tab(Text, Context, Sources, 1024, false);
	ASSERT_TRUE(Prefix);
	EXPECT_EQ(Prefix->m_Text, "cl_show_ 1");
	EXPECT_EQ(Cycle.Selected(), -1);
	const auto First = Cycle.Tab(Prefix->m_Text, Context, Sources, 1024, false);
	ASSERT_TRUE(First);
	EXPECT_EQ(First->m_Text, "cl_show_fps 1");
	const auto Last = Cycle.Tab(First->m_Text, Context, Sources, 1024, true);
	ASSERT_TRUE(Last);
	EXPECT_EQ(Last->m_Text, "cl_show_hud 1");
}

TEST(QmConsoleCompletion, UniqueCommandAddsSpaceOnlyWhenThereIsRoomAndNoDelimiter)
{
	const auto Sources = CompletionSources();
	const auto Context = Analyze("bin", 3, Sources).m_Completion;
	CCompletionCycle Cycle;
	EXPECT_FALSE(Cycle.Tab("bin", Context, Sources, 5, false));
	const auto Edit = Cycle.Tab("bin", Context, Sources, 6, false);
	ASSERT_TRUE(Edit);
	EXPECT_EQ(Edit->m_Text, "bind ");
}

TEST(QmConsoleCompletion, GhostNeedsAnEndOfLinePrefixAndAcceptsTheRankedCandidate)
{
	const auto Sources = CompletionSources();
	const std::string Text = "Cl_Sh";
	const auto Context = Analyze(Text, Text.size(), Sources).m_Completion;
	EXPECT_EQ(GhostText(Text, Text.size(), Context, {}), "ow_fps");
	EXPECT_TRUE(GhostText(Text, 3, Context, {}).empty());
	for(const SGhostInput State : {SGhostInput{.m_Searching = true}, SGhostInput{.m_Hidden = true},
		    SGhostInput{.m_HasSelection = true}, SGhostInput{.m_Composing = true}, SGhostInput{.m_Cycling = true}})
	{
		EXPECT_TRUE(GhostText(Text, Text.size(), Context, State).empty());
		EXPECT_FALSE(AcceptGhost(Text, Text.size(), Context, State, Sources, 1024));
	}
	const auto Edit = AcceptGhost(Text, Text.size(), Context, {}, Sources, 1024);
	ASSERT_TRUE(Edit);
	EXPECT_EQ(Edit->m_Text, "cl_show_fps");
	EXPECT_EQ(Edit->m_Cursor, Edit->m_Text.size());
}

TEST(QmConsoleCompletion, QuotedFreeTextCompletesCommandsWithoutTouchingTheClosingQuote)
{
	const auto Sources = CompletionSources();
	for(const std::string_view Text : {"# cl_sh", "echo cl_sh", "echo 1; # +ju"})
	{
		SCOPED_TRACE(Text);
		EXPECT_TRUE(Analyze(Text, Text.size(), Sources).m_Completion.m_vCandidates.empty());
	}
	for(const std::string_view Text : {"say \"cl_sh", "say \"cl_sh\""})
	{
		SCOPED_TRACE(Text);
		const size_t Cursor = Text.ends_with('"') ? Text.size() - 1 : Text.size();
		const auto Context = Analyze(Text, Cursor, Sources).m_Completion;
		ASSERT_FALSE(Context.m_vCandidates.empty());
		const auto Edit = ApplyCompletion(Text, Context, Context.m_vCandidates.front(), Sources, 1024);
		ASSERT_TRUE(Edit);
		EXPECT_EQ(Edit->m_Text, Text.ends_with('"') ? "say \"cl_show_fps\"" : "say \"cl_show_fps");
	}
	for(const std::pair<std::string_view, std::string_view> Case : {
		    std::pair<std::string_view, std::string_view>{"say \"bin", "say \"bind "},
		    std::pair<std::string_view, std::string_view>{"say \"bin\"", "say \"bind\""},
	    })
	{
		SCOPED_TRACE(Case.first);
		const size_t Cursor = Case.first.ends_with('"') ? Case.first.size() - 1 : Case.first.size();
		const auto Context = Analyze(Case.first, Cursor, Sources).m_Completion;
		ASSERT_EQ(Context.m_Role, ERole::COMMAND);
		ASSERT_FALSE(Context.m_vCandidates.empty());
		const auto Edit = ApplyCompletion(Case.first, Context, Context.m_vCandidates.front(), Sources, 1024);
		ASSERT_TRUE(Edit);
		EXPECT_EQ(Edit->m_Text, Case.second);
	}
}

TEST(QmConsoleCompletion, GhostShowsThePathSuffixBeforeAcceptanceAddsQuotes)
{
	const auto Sources = CompletionSources();
	const std::string Text = "exec qm_bind/a";
	const auto Context = Analyze(Text, Text.size(), Sources).m_Completion;
	EXPECT_EQ(GhostText(Text, Text.size(), Context, {}), " file.cfg");
	const auto Edit = AcceptGhost(Text, Text.size(), Context, {}, Sources, 1024);
	ASSERT_TRUE(Edit);
	EXPECT_EQ(Edit->m_Text, "exec \"qm_bind/a file.cfg\"");
}
