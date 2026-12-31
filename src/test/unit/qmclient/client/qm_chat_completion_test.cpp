#include <game/client/components/qmclient/chat_command_hud.h>
#include <game/client/components/qmclient/chat_command_preview.h>
#include <game/client/components/qmclient/chat_emoji_hud.h>

#include <gtest/gtest.h>

TEST(QmChatCompletion, OrdinaryTextSkipsCommandsButEmptyDraftCanOfferWhisper)
{
	EXPECT_FALSE(CQmChatCommandHud::NeedsCommandSource("今天 /rank", true));
	EXPECT_FALSE(CQmChatCommandHud::NeedsCommandSource("/rank", false));
	EXPECT_FALSE(CQmChatCommandHud::NeedsCommandSource(nullptr, true));
	EXPECT_TRUE(CQmChatCommandHud::NeedsCommandSource("", true));
	EXPECT_TRUE(CQmChatCommandHud::NeedsCommandSource("/", true));
}

TEST(QmChatCompletion, LooksUpOnlyMatchesAndAcceptsTheDisplayedRankedCandidate)
{
	CQmChatCommandHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("/ra", 3, true, 1));
	int HelpCalls = 0;
	int UsageCalls = 0;
	const auto Add = [&](const char *pName, const char *pParams, unsigned Count) {
		Hud.AddServerCommandLazy(pName, pParams, [&] {
			++HelpCalls;
			return pName; }, [&] {
			++UsageCalls;
			return SQmChatCommandUsage{Count, 0}; });
	};
	Add("team", "", 100);
	Add("race", "", 1);
	Add("trace", "", 80);
	Add("rank", "<player>", 2);
	Hud.EndUpdate();
	ASSERT_EQ(Hud.Count(), 3);
	EXPECT_EQ(HelpCalls, 3);
	EXPECT_EQ(UsageCalls, 3);
	EXPECT_EQ(Hud.Candidate(0).m_Detail, "rank");
	EXPECT_EQ(Hud.Candidate(1).m_Name, "/race");
	EXPECT_EQ(Hud.Candidate(2).m_Name, "/trace");
	EXPECT_EQ(Hud.GhostText("/ra", 3), "nk ");
	EXPECT_TRUE(Hud.GhostText("/ra", 3, true).empty());
	EXPECT_TRUE(Hud.GhostText("/ra", 2).empty());
	ASSERT_TRUE(Hud.MoveSelection(1, "/ra", 3));
	ASSERT_TRUE(Hud.MoveSelection(1, "/ra", 3));
	EXPECT_EQ(Hud.GhostText("/ra", 3), "ce");
	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.AcceptGhost("/ra", 3, Completion, Cursor));
	EXPECT_EQ(Completion, "/race");
	EXPECT_EQ(Cursor, 5U);
	EXPECT_TRUE(Hud.GhostText("/ra", 3).empty());
}

TEST(QmChatCompletion, EqualRankKeepsServerOrderAndRevisionReplacesGhost)
{
	CQmChatCommandHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("/r", 2, true, 1));
	Hud.AddServerCommand("rank", "", "first");
	Hud.AddServerCommand("Rank", "", "second");
	Hud.EndUpdate();
	ASSERT_EQ(Hud.Count(), 2);
	EXPECT_EQ(Hud.Candidate(0).m_Detail, "first");
	EXPECT_EQ(Hud.Candidate(1).m_Detail, "second");
	EXPECT_EQ(Hud.GhostText("/r", 2), "ank");
	EXPECT_FALSE(Hud.BeginUpdate("/r", 2, true, 1));
	ASSERT_TRUE(Hud.BeginUpdate("/r", 2, true, 2));
	Hud.AddServerCommand("race", "", "new");
	Hud.EndUpdate();
	EXPECT_EQ(Hud.GhostText("/r", 2), "ace");
	EXPECT_TRUE(Hud.GhostText("/w", 2).empty());
}

TEST(QmChatCompletion, HelpArgumentRejectsUnmatchedNamesBeforeLookingUpDetails)
{
	CQmChatCommandHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("/help ra", 8, true, 1));
	ASSERT_TRUE(Hud.ResolveArgumentSpec("?r[command]", "Show help"));
	int Lookups = 0;
	const auto Help = [&] {
		++Lookups;
		return "details";
	};
	Hud.AddCommandArgumentLazy("team", Help);
	Hud.AddCommandArgumentLazy("rank", Help);
	Hud.EndUpdate();
	EXPECT_EQ(Lookups, 1);
	ASSERT_EQ(Hud.Count(), 1);
	EXPECT_EQ(Hud.Candidate(0).m_Detail, "details");
	EXPECT_EQ(Hud.GhostText("/help ra", 8), "nk");
}

TEST(QmChatCompletion, WhisperMatchesBeforeRankingAndQuotesTheSelectedPlayer)
{
	CQmChatCommandHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("/w Al", 5, true, 1));
	ASSERT_TRUE(Hud.ResolveArgumentSpec("s[player name] r[message]", "Whisper"));
	int Lookups = 0;
	const auto Context = [&] {
		++Lookups;
		return CQmChatCommandHud::SPlayerContext{"Recent whisper", 1, 10};
	};
	Hud.AddPlayerCandidateLazy("Bob", Context);
	Hud.AddPlayerCandidate("Alan", "Friend", 5);
	Hud.AddPlayerCandidateLazy("Alice West", Context);
	Hud.EndUpdate();
	EXPECT_EQ(Lookups, 1);
	ASSERT_EQ(Hud.Count(), 2);
	EXPECT_EQ(Hud.Candidate(0).m_Label, "Alice West");
	EXPECT_EQ(Hud.GhostText("/w Al", 5), "ice West ");
	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.AcceptGhost("/w Al", 5, Completion, Cursor));
	EXPECT_EQ(Completion, "/w \"Alice West\" ");
	EXPECT_EQ(Cursor, Completion.size());
}

TEST(QmChatCompletion, PreviewQueriesServerOnceOnlyForNonBuiltinCommands)
{
	const QmChatCommandPreview::SCommandInfo Command = {"timeout", "<seconds>", "Server timeout"};
	char aPreview[256];
	int Lookups = 0;
	const auto Lookup = [&](const char *pName) {
		++Lookups;
		return str_comp(pName, Command.m_pName) == 0 ? &Command : nullptr;
	};
	EXPECT_FALSE(QmChatCommandPreview::BuildWithLookup("你好", Lookup, aPreview, sizeof(aPreview)));
	EXPECT_TRUE(QmChatCommandPreview::BuildWithLookup("/rank Alice", Lookup, aPreview, sizeof(aPreview)));
	EXPECT_EQ(Lookups, 0);
	ASSERT_TRUE(QmChatCommandPreview::BuildWithLookup("/timeout 60", Lookup, aPreview, sizeof(aPreview)));
	EXPECT_EQ(Lookups, 1);
	EXPECT_NE(str_find(aPreview, "/timeout <seconds>"), nullptr);
	EXPECT_FALSE(QmChatCommandPreview::BuildWithLookup("/unknown", Lookup, aPreview, sizeof(aPreview)));
	EXPECT_EQ(Lookups, 2);
	EXPECT_STREQ(aPreview, "");
}

TEST(QmChatCompletion, EmojiMatchingStopsAtCursorAndPreservesFullWidthColon)
{
	CQmChatEmojiHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("chat", 4, true));
	EXPECT_FALSE(Hud.NeedsEmojiCandidates());
	const char *pDraft = "：HEold 尾";
	const size_t PrefixEnd = str_length("：HE");
	ASSERT_TRUE(Hud.BeginUpdate(pDraft, PrefixEnd, true));
	ASSERT_TRUE(Hud.NeedsEmojiCandidates());
	Hud.AddEmoji(":h");
	Hud.AddEmoji(":hello");
	Hud.AddEmoji(":wave");
	Hud.EndUpdate();
	ASSERT_EQ(Hud.Count(), 1);
	EXPECT_EQ(Hud.Candidate(0).m_Code, ":hello");
	ASSERT_TRUE(Hud.MoveSelection(1, pDraft, PrefixEnd));
	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.CompleteSelected(pDraft, PrefixEnd, Completion, Cursor));
	EXPECT_EQ(Completion, "：hello 尾");
	EXPECT_EQ(Cursor, static_cast<size_t>(str_length("：hello")));
	EXPECT_FALSE(Hud.NeedsEmojiCandidates());
}
