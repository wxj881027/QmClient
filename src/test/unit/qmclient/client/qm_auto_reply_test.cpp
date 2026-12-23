#include <game/client/components/qmclient/auto_reply.h>

#include <gtest/gtest.h>

using qm_auto_reply::CSendState;
using qm_auto_reply::EKind;

TEST(QmAutoReply, EscapesWhisperRecipientQuotesAndBackslashes)
{
	EXPECT_EQ(qm_auto_reply::Whisper("A\" B\\C", "hello"), "/w \"A\\\" B\\\\C\" hello");
	EXPECT_EQ(qm_auto_reply::Whisper("Two Words", "快来救我", true), "/whisper \"Two Words\" 快来救我");
}

TEST(QmAutoReply, EmptyRecipientOrBlankCustomTextProducesNoCommand)
{
	EXPECT_TRUE(qm_auto_reply::Whisper("", "bbb").empty());
	EXPECT_TRUE(qm_auto_reply::Whisper("Bob", " \t　").empty());
}

TEST(QmAutoReply, IncomingWhispersReachBothConnectionsWithoutDuplicatingPublicChat)
{
	for(int Active = 0; Active < 2; ++Active)
	{
		SCOPED_TRACE(Active);
		EXPECT_TRUE(qm_auto_reply::ShouldHandle(Active, Active, 0, false));
		EXPECT_FALSE(qm_auto_reply::ShouldHandle(!Active, Active, 0, false));
		EXPECT_TRUE(qm_auto_reply::ShouldHandle(!Active, Active, TEAM_WHISPER_RECV, false));
		EXPECT_FALSE(qm_auto_reply::ShouldHandle(Active, Active, TEAM_WHISPER_SEND, false));
		EXPECT_FALSE(qm_auto_reply::ShouldHandle(Active, Active, TEAM_WHISPER_RECV, true));
	}
}

TEST(QmAutoReply, SuccessfulStatusReplyIsRememberedBeforeServerEcho)
{
	CSendState State;
	int Sends = 0;
	const auto Send = [&] { ++Sends; return true; };
	EXPECT_TRUE(State.TrySend(0, 1, "Alice", EKind::AWAY, "away", 0, 3, Send));
	EXPECT_FALSE(State.TrySend(0, 1, "Alice", EKind::AWAY, "away", 4, 3, Send));
	EXPECT_EQ(Sends, 1);
}

TEST(QmAutoReply, AlternatingSendersDoNotDefeatStatusDeduplication)
{
	CSendState State;
	const auto Send = [] { return true; };
	EXPECT_TRUE(State.TrySend(0, 1, "Alice", EKind::MUTED, "muted", 0, 0, Send));
	EXPECT_TRUE(State.TrySend(0, 2, "Bob", EKind::MUTED, "muted", 0, 0, Send));
	EXPECT_FALSE(State.TrySend(0, 1, "Alice", EKind::MUTED, "muted", 0, 0, Send));
}

TEST(QmAutoReply, FailedSendDoesNotConsumeCooldownOrDeduplication)
{
	CSendState State;
	EXPECT_FALSE(State.TrySend(1, 1, "Alice", EKind::AWAY, "away", 0, 3, [] { return false; }));
	EXPECT_TRUE(State.TrySend(1, 1, "Alice", EKind::AWAY, "away", 0, 3, [] { return true; }));
}

TEST(QmAutoReply, CooldownIsSharedByReplyKindsAndConnections)
{
	CSendState State;
	const auto Send = [] { return true; };
	EXPECT_TRUE(State.TryQiaFen(0, 3, Send));
	EXPECT_FALSE(State.TrySend(1, 2, "Bob", EKind::AWAY, "away", 2, 3, Send));
	EXPECT_TRUE(State.TrySend(1, 2, "Bob", EKind::AWAY, "away", 3, 3, Send));
}

TEST(QmAutoReply, ReturningToWindowAllowsReplyDuringNextAwaySession)
{
	CSendState State;
	const auto Send = [] { return true; };
	State.UpdateStatus(true, true);
	EXPECT_TRUE(State.TrySend(0, 1, "Alice", EKind::AWAY, "away", 0, 0, Send));
	EXPECT_TRUE(State.TrySend(0, 2, "Bob", EKind::MUTED, "muted", 0, 0, Send));
	State.UpdateStatus(true, false);
	State.UpdateStatus(true, true);
	EXPECT_TRUE(State.TrySend(0, 1, "Alice", EKind::AWAY, "away", 1, 0, Send));
	EXPECT_FALSE(State.TrySend(0, 2, "Bob", EKind::MUTED, "muted", 1, 0, Send));
}

TEST(QmAutoReply, RecipientIdentityAndConnectionArePartOfDeduplication)
{
	CSendState State;
	const auto Send = [] { return true; };
	EXPECT_TRUE(State.TrySend(0, 1, "Alice", EKind::MUTED, "muted", 0, 0, Send));
	EXPECT_TRUE(State.TrySend(0, 1, "Bob", EKind::MUTED, "muted", 0, 0, Send));
	EXPECT_TRUE(State.TrySend(1, 1, "Bob", EKind::MUTED, "muted", 0, 0, Send));
}

TEST(QmAutoReply, ResetAllowsFirstReplyInNewServerSession)
{
	CSendState State;
	const auto Send = [] { return true; };
	EXPECT_TRUE(State.TrySend(0, 1, "Alice", EKind::MUTED, "muted", 100, 3, Send));
	State.ResetSession();
	EXPECT_TRUE(State.TrySend(0, 1, "Alice", EKind::MUTED, "muted", 0, 3, Send));
}

TEST(QmAutoReply, QiaFenRecognizesWholePublicInvitationsWithPunctuation)
{
	for(const char *pText : {"恰分", "　恰分吗？ ", "恰的改名!", "恰分的改名", "有人要恰分吗?!", "恰分的名字后面加恰。"})
		EXPECT_TRUE(qm_auto_reply::IsQiaFenInvitation(0, pText)) << pText;
}

TEST(QmAutoReply, QiaFenIgnoresDiscussionCommandsAndNonPublicMessages)
{
	for(const char *pText : {"", "/恰分", "不恰分", "恰分？我不需要", "恰分的改名了吗", "恰分的改名X", "怎么恰分", "恰"})
		EXPECT_FALSE(qm_auto_reply::IsQiaFenInvitation(0, pText)) << pText;
	EXPECT_FALSE(qm_auto_reply::IsQiaFenInvitation(1, "恰分"));
	EXPECT_FALSE(qm_auto_reply::IsQiaFenInvitation(TEAM_WHISPER_RECV, "恰分"));
}

TEST(QmAutoReply, QiaFenAppendsOneCompleteSuffixOnlyWhenItFits)
{
	char aName[16] = "一二三四";
	EXPECT_TRUE(qm_auto_reply::AppendQia(aName));
	EXPECT_STREQ(aName, "一二三四恰");
	char aAlreadyNamed[16] = "Alice恰";
	EXPECT_FALSE(qm_auto_reply::AppendQia(aAlreadyNamed));
	EXPECT_STREQ(aAlreadyNamed, "Alice恰");
	char aTooLong[16] = "一二三四5";
	EXPECT_FALSE(qm_auto_reply::AppendQia(aTooLong));
	EXPECT_STREQ(aTooLong, "一二三四5");
	char aEmpty[16] = "";
	EXPECT_FALSE(qm_auto_reply::AppendQia(aEmpty));
}

TEST(QmAutoReply, QiaFenCooldownOutlivesServerChangesAndExpiresAtTenMinutes)
{
	CSendState State;
	int Sends = 0;
	const auto Send = [&] { ++Sends; return true; };
	ASSERT_TRUE(State.TryQiaFen(0, 0, Send));
	State.ResetSession();
	EXPECT_FALSE(State.TryQiaFen(600 * time_freq() - 1, 0, Send));
	EXPECT_TRUE(State.TryQiaFen(600 * time_freq(), 0, Send));
	EXPECT_EQ(Sends, 2);
}

TEST(QmAutoReply, FailedQiaFenWhisperConsumesNeitherCooldown)
{
	CSendState State;
	EXPECT_FALSE(State.TryQiaFen(100, 10, [] { return false; }));
	EXPECT_TRUE(State.TryQiaFen(101, 10, [] { return true; }));
}

TEST(QmAutoReply, StatusReplyUsesOnlyTheShortCooldownBeforeQiaFen)
{
	CSendState State;
	const auto Send = [] { return true; };
	ASSERT_TRUE(State.TrySend(0, 1, "Alice", EKind::AWAY, "away", 0, 3, Send));
	EXPECT_FALSE(State.TryQiaFen(2, 3, Send));
	EXPECT_TRUE(State.TryQiaFen(3, 3, Send));
}
