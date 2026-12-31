#include <game/client/components/qmclient/chat_bubble_state.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>

#include <string>

namespace
{
	struct SText
	{
		bool m_FailDelete = false;
		void DeleteTextContainer(STextContainerIndex &Index)
		{
			if(Index.m_Index < 0)
				return;
			if(m_FailDelete)
				throw std::bad_alloc();
			Index.m_UseCount->Invalidate();
			Index.Reset();
		}
	};
	struct SLayoutText : SText
	{
		vec2 m_Size = vec2(40, 10);
		int m_Created = 0;
		int m_Uploads = 0;
		bool m_RejectUpload = false;
		void PublishTextContainer(const STextContainerIndex &Index)
		{
			ASSERT_TRUE(Index.Valid());
			++m_Uploads;
			if(m_RejectUpload)
				throw std::bad_alloc();
		}
		uint64_t m_Revision = 7;
		bool CreateTextContainer(STextContainerIndex &Index, CTextCursor *, const char *)
		{
			Index.BindGlyphAtlas(nullptr);
			Index.m_Index = ++m_Created;
			return true;
		}
		STextBoundingBox GetBoundingBoxTextContainer(STextContainerIndex)
		{
			STextBoundingBox Result{};
			Result.m_W = m_Size.x;
			Result.m_H = m_Size.y;
			return Result;
		}
		uint64_t GlyphAtlasRevision() const { return m_Revision; }
	};
}

TEST(QmChatBubbleState, SameTickReplacementAndInPlaceTypingRecomputeTheDisplayedSource)
{
	CQmChatBubbleInbox Inbox;
	CQmChatBubbleState State;
	const auto &Message = Inbox.Message(0);
	Inbox.Publish(0, "你好", {}, 10, 20);
	State.PrepareContent(Message, nullptr);
	EXPECT_EQ(State.m_CachedCharacters, 2);
	Inbox.Publish(0, ":ax", {}, 10, 20);
	State.PrepareContent(Message, nullptr);
	EXPECT_STREQ(State.m_aCachedText, ":ax");
	EXPECT_EQ(State.m_CachedCharacters, 3);
	EXPECT_EQ(State.m_CachedEmojiMessage.m_Single, EQmChatEmoji::NONE);
	char aInput[32] = ":ax";
	State.PrepareContent(Message, aInput);
	EXPECT_EQ(State.m_CachedEmojiMessage.m_Single, EQmChatEmoji::LOVE);
	str_copy(aInput, "好 :ax");
	State.PrepareContent(Message, aInput);
	EXPECT_EQ(State.m_CachedCharacters, 5);
	EXPECT_EQ(State.m_CachedEmojiMessage.m_Mask, QmChatEmojiBit(EQmChatEmoji::LOVE));
	State.PrepareContent(Message, nullptr);
	EXPECT_EQ(State.m_CachedEmojiMessage.m_Mask, 0u);
	EXPECT_EQ(State.m_CachedCharacters, 3);
}

TEST(QmChatBubbleState, LiveContainerRebuildsWhenGlyphAtlasChanges)
{
	SLayoutText Text;
	CQmChatBubbleState State;
	State.PrepareLayout(Text, 14, 230, "text");
	State.PrepareLayout(Text, 14, 230, "text");
	EXPECT_EQ(Text.m_Created, 1);
	EXPECT_EQ(Text.m_Uploads, 1);
	++Text.m_Revision;
	Text.m_Size.x = 80;
	State.PrepareLayout(Text, 14, 230, "text");
	EXPECT_EQ(Text.m_Created, 2);
	EXPECT_EQ(Text.m_Uploads, 2);
	EXPECT_EQ(State.m_CachedTextWidth, 80);
	State.Reset(Text);
}

TEST(QmChatBubbleState, CachedInlineTokensPreserveUnreadyTextAndUseCurrentFontAndOrigin)
{
	CQmChatBubbleState State;
	State.PrepareContent({}, "好 ：ax: :bx!");
	const auto Layout = [&](uint32_t Mask, float Size) {
		CTextCursor Cursor;
		Cursor.m_FontSize = Size;
		Cursor.m_LineWidth = 200;
		Cursor.SetPosition(vec2(8, 7));
		std::string Text;
		State.LayoutInlineEmojis(Cursor, Mask, [&](const char *pText, int Length) {
			Text.append(pText, Length < 0 ? str_length(pText) : Length);
		}, [&](EQmChatEmoji Emoji, const CUIRect &Rect) {
			EXPECT_EQ(Rect.w, Size);
			EXPECT_EQ(Rect.y, 7);
			EXPECT_EQ(Rect.x, Cursor.m_X - Size);
			Text += Emoji == EQmChatEmoji::LOVE ? "+" : "-";
		});
		return Text;
	};
	const uint32_t Love = QmChatEmojiBit(EQmChatEmoji::LOVE);
	const uint32_t No = QmChatEmojiBit(EQmChatEmoji::NO);
	EXPECT_EQ(Layout(Love, 14), "好 + :bx!");
	EXPECT_EQ(Layout(Love | No, 20), "好 + -!");
	EXPECT_EQ(Layout(0, 14), "好 ：ax: :bx!");
	EXPECT_EQ(Layout(No, 14), "好 ：ax: -!");
	State.PrepareContent({}, ":bx :ax");
	EXPECT_EQ(Layout(No, 18), "- :ax");
}

TEST(QmChatBubbleState, FailedFadeReleaseKeepsContentUntilTheContainerCanBeReturned)
{
	SLayoutText Text;
	CQmChatBubbleState State;
	State.PrepareContent({}, "好");
	State.PrepareLayout(Text, 14, 230, State.m_aCachedText);
	Text.m_FailDelete = true;
	EXPECT_THROW(State.FinishFade(Text), std::bad_alloc);
	EXPECT_TRUE(State.HasTextResources());
	EXPECT_STREQ(State.m_aCachedText, "好");
	Text.m_FailDelete = false;
	State.FinishFade(Text);
	EXPECT_FALSE(State.HasTextResources());
	EXPECT_EQ(State.m_CachedCharacters, 0);
	EXPECT_STREQ(State.m_aCachedText, "");
	EXPECT_STREQ(State.m_aLayoutText, "");
}

TEST(QmChatBubbleState, FullInputKeepsTheLastInlineTokenAndByteOffset)
{
	CQmChatBubbleState State;
	std::string Text = ":ax";
	while(Text.size() + 4 < sizeof(State.m_aCachedText))
		Text += " :ax";
	ASSERT_EQ(Text.size(), sizeof(State.m_aCachedText) - 1);
	State.PrepareContent({}, Text.c_str());
	CTextCursor Cursor;
	Cursor.m_FontSize = 12;
	int Images = 0;
	State.LayoutInlineEmojis(Cursor, QmChatEmojiBit(EQmChatEmoji::LOVE), [&](const char *, int Length) {
		if(Length > 0)
			Cursor.m_CharCount += Length;
	}, [&](EQmChatEmoji, const CUIRect &) { ++Images; });
	EXPECT_EQ(Images, 64);
	EXPECT_EQ(Cursor.m_CharCount, 255);
}

TEST(QmChatBubbleState, InvalidInitialMetricsRemainOwnedAndRetryable)
{
	SLayoutText Text;
	CQmChatBubbleState State;
	Text.m_Size.x = std::numeric_limits<float>::infinity();
	EXPECT_THROW(State.PrepareLayout(Text, 14, 230, "message"), std::length_error);
	EXPECT_FALSE(State.m_TextContainerIndex.Valid());
	EXPECT_TRUE(State.HasTextResources());
	EXPECT_STREQ(State.m_aLayoutText, "");
	EXPECT_EQ(State.m_CachedTextWidth, 0);
	Text.m_Size = vec2(40, 10);
	State.PrepareLayout(Text, 14, 230, "message");
	EXPECT_TRUE(State.m_TextContainerIndex.Valid());
	EXPECT_EQ(Text.m_Created, 2);
	EXPECT_EQ(State.m_CachedTextWidth, 40);
	EXPECT_STREQ(State.m_aLayoutText, "message");
	State.Reset(Text);
	EXPECT_FALSE(State.HasTextResources());
}

TEST(QmChatBubbleState, InvalidRefreshDoesNotPublishItsMetricsAndCanRecover)
{
	SLayoutText Text;
	CQmChatBubbleState State;
	State.PrepareLayout(Text, 14, 230, "old");
	Text.m_Size.y = -1;
	EXPECT_THROW(State.PrepareLayout(Text, 16, 230, "new"), std::length_error);
	EXPECT_FALSE(State.m_TextContainerIndex.Valid());
	EXPECT_TRUE(State.HasTextResources());
	EXPECT_EQ(State.m_CachedFontSize, 14);
	EXPECT_EQ(State.m_CachedTextHeight, 10);
	EXPECT_STREQ(State.m_aLayoutText, "old");
	Text.m_Size = vec2(60, 12);
	State.PrepareLayout(Text, 16, 230, "new");
	EXPECT_TRUE(State.m_TextContainerIndex.Valid());
	EXPECT_EQ(State.m_CachedFontSize, 16);
	EXPECT_EQ(State.m_CachedTextHeight, 12);
	EXPECT_STREQ(State.m_aLayoutText, "new");
	State.Reset(Text);
}

TEST(QmChatBubbleState, RejectedUploadKeepsOldDimensionsAndDoesNotPublishReplacementKey)
{
	SLayoutText Text;
	CQmChatBubbleState State;
	State.PrepareLayout(Text, 14, 230, "old");
	Text.m_Size = vec2(110, 23);
	Text.m_RejectUpload = true;
	EXPECT_THROW(State.PrepareLayout(Text, 16, 320, "new"), std::bad_alloc);
	EXPECT_FALSE(State.m_TextContainerIndex.Valid());
	EXPECT_EQ(State.m_CachedTextWidth, 40);
	EXPECT_EQ(State.m_CachedTextHeight, 10);
	EXPECT_EQ(State.m_CachedFontSize, 14);
	EXPECT_EQ(State.m_CachedLineWidth, 230);
	EXPECT_STREQ(State.m_aLayoutText, "old");
	Text.m_RejectUpload = false;
	State.PrepareLayout(Text, 16, 320, "new");
	EXPECT_TRUE(State.m_TextContainerIndex.Valid());
	EXPECT_EQ(State.m_CachedTextWidth, 110);
	EXPECT_EQ(State.m_CachedTextHeight, 23);
	EXPECT_EQ(State.m_CachedFontSize, 16);
	EXPECT_EQ(State.m_CachedLineWidth, 320);
	EXPECT_STREQ(State.m_aLayoutText, "new");
	State.Reset(Text);
}

TEST(QmChatBubbleState, RepeatedResetDoesNotAllocateANewUsageIdentity)
{
	SText Text;
	CQmChatBubbleState State;
	const auto *pUsage = State.m_TextContainerIndex.m_UseCount.get();
	State.m_Initialized = State.m_LastVisible = State.m_LastTyping = true;
	State.m_LastChatBubbleStartTick = 99;
	State.m_CachedTextWidth = 100;
	str_copy(State.m_aCachedText, "old message");
	bool Triggered = false;
	{
		CPredictionAllocationFailure Fault;
		State.Reset(Text);
		State.Reset(Text);
		Triggered = Fault.Triggered();
	}
	EXPECT_FALSE(Triggered);
	EXPECT_EQ(State.m_TextContainerIndex.m_UseCount.get(), pUsage);
	EXPECT_FALSE(State.m_Initialized);
	EXPECT_FALSE(State.m_LastVisible);
	EXPECT_FALSE(State.m_LastTyping);
	EXPECT_EQ(State.m_LastChatBubbleStartTick, 0);
	EXPECT_EQ(State.m_CachedTextWidth, 0);
	EXPECT_STREQ(State.m_aCachedText, "");
	EXPECT_TRUE(std::isnan(State.m_LastTargetAlpha));
}

TEST(QmChatBubbleState, ResetDeletionFailureClearsDisplayMetadataButKeepsTheOwner)
{
	SText Text;
	CQmChatBubbleState State;
	State.m_TextContainerIndex.BindGlyphAtlas(nullptr);
	State.m_TextContainerIndex.m_Index = 7;
	State.m_Initialized = true;
	str_copy(State.m_aCachedText, "old message");
	Text.m_FailDelete = true;
	EXPECT_THROW(State.Reset(Text), std::bad_alloc);
	EXPECT_FALSE(State.m_Initialized);
	EXPECT_STREQ(State.m_aCachedText, "");
	EXPECT_TRUE(State.HasTextResources());
	EXPECT_EQ(State.m_TextContainerIndex.m_Index, 7);
	Text.m_FailDelete = false;
	State.Reset(Text);
	EXPECT_FALSE(State.HasTextResources());
}

TEST(QmChatBubbleState, InitializationIsPublishedOnlyAfterAllSeedsSucceed)
{
	SText Text;
	CQmChatBubbleState State;
	EXPECT_THROW(State.Initialize(Text, [] { throw std::bad_alloc(); }), std::bad_alloc);
	EXPECT_FALSE(State.m_Initialized);
	bool Seeded = false;
	State.Initialize(Text, [&] { Seeded = true; });
	EXPECT_TRUE(Seeded);
	EXPECT_TRUE(State.m_Initialized);
}

TEST(QmChatBubbleState, IdlePlayersDoNotCreateOrRefreshAnimationTracks)
{
	SText Text;
	CQmChatBubbleState State;
	int Reads = 0;
	int Seeds = 0;
	const auto Ready = [&] {
		++Reads;
		return true;
	};
	const auto Seed = [&] { ++Seeds; };
	EXPECT_FALSE(State.PrepareAnimation(Text, false, Ready, Seed));
	EXPECT_EQ(Seeds, 0);
	EXPECT_TRUE(State.PrepareAnimation(Text, true, Ready, Seed));
	EXPECT_EQ(Seeds, 1);
	str_copy(State.m_aCachedText, "fading");
	EXPECT_TRUE(State.PrepareAnimation(Text, false, Ready, Seed));
	EXPECT_EQ(Reads, 1);
	State.m_aCachedText[0] = '\0';
	EXPECT_FALSE(State.PrepareAnimation(Text, false, Ready, Seed));
	EXPECT_EQ(Reads, 1);
	EXPECT_EQ(Seeds, 1);
}

TEST(QmChatBubbleState, MissingAnimationTrackDropsExpiredTextAndRestartsForNewMessages)
{
	SText Text;
	CQmChatBubbleState State;
	State.Initialize(Text, [] {});
	str_copy(State.m_aCachedText, "old");
	int Seeds = 0;
	const auto Missing = [] { return false; };
	const auto Seed = [&] { ++Seeds; };
	EXPECT_FALSE(State.PrepareAnimation(Text, false, Missing, Seed));
	EXPECT_STREQ(State.m_aCachedText, "");
	EXPECT_TRUE(State.PrepareAnimation(Text, true, Missing, Seed));
	EXPECT_EQ(Seeds, 2);
}

TEST(QmChatBubbleState, ClientSlotResetsTracksOnceAndRetriesPartialFailures)
{
	SText Text;
	CQmChatBubbleState State;
	int Resets = 0;
	const auto Clear = [&] { ++Resets; };
	State.ResetForReuse(Text, Clear);
	EXPECT_EQ(Resets, 0);
	EXPECT_THROW(State.Initialize(Text, [] { throw std::bad_alloc(); }), std::bad_alloc);
	EXPECT_THROW(State.ResetForReuse(Text, [] { throw std::bad_alloc(); }), std::bad_alloc);
	State.ResetForReuse(Text, Clear);
	State.ResetForReuse(Text, Clear);
	EXPECT_EQ(Resets, 1);
	State.Initialize(Text, [] {});
	str_copy(State.m_aCachedText, "old");
	State.m_TextContainerIndex.BindGlyphAtlas(nullptr);
	State.m_TextContainerIndex.m_Index = 7;
	Text.m_FailDelete = true;
	EXPECT_THROW(State.ResetForReuse(Text, Clear), std::bad_alloc);
	EXPECT_EQ(Resets, 1);
	Text.m_FailDelete = false;
	State.ResetForReuse(Text, Clear);
	EXPECT_EQ(Resets, 2);
	EXPECT_FALSE(State.HasTextResources());
	EXPECT_STREQ(State.m_aCachedText, "");
}

TEST(QmChatBubbleFrame, PreparationAllocationFailureReturnsFalse)
{
	CQmChatBubbleFrame Frame;
	EXPECT_FALSE(Frame.Run([] { throw std::bad_alloc(); }));
}

TEST(QmChatBubbleFrame, PreparationLengthFailureReturnsFalse)
{
	CQmChatBubbleFrame Frame;
	EXPECT_FALSE(Frame.Run([] { throw std::length_error("bubble"); }));
}

TEST(QmChatBubbleFrame, DrawingAllocationFailurePropagates)
{
	CQmChatBubbleFrame Frame;
	EXPECT_THROW(Frame.Run([&] {
		Frame.BeginDrawing();
		throw std::bad_alloc();
	}),
		std::bad_alloc);
}

TEST(QmChatBubbleFrame, UnexpectedPreparationExceptionPropagates)
{
	CQmChatBubbleFrame Frame;
	EXPECT_THROW(Frame.Run([] { throw 7; }), int);
}

TEST(QmChatBubbleFrame, ReusingTheFrameStartsBeforeTheDrawingBoundaryAgain)
{
	CQmChatBubbleFrame Frame;
	ASSERT_TRUE(Frame.Run([&] { Frame.BeginDrawing(); }));
	EXPECT_FALSE(Frame.Run([] { throw std::bad_alloc(); }));
}

TEST(QmChatBubbleFrame, AdmissionAndDrawingMarkerDoNotAllocate)
{
	bool Completed = false, Triggered = false;
	{
		CPredictionAllocationFailure Fault;
		CQmChatBubbleFrame Frame;
		Completed = Frame.Run([&] { Frame.BeginDrawing(); });
		Triggered = Fault.Triggered();
	}
	EXPECT_TRUE(Completed);
	EXPECT_FALSE(Triggered);
}

TEST(QmChatBubbleInbox, PublishesOwnedMessagesAndKeepsFadeUntilSleep)
{
	CQmChatBubbleInbox Inbox;
	EXPECT_TRUE(Inbox.Candidates().empty());
	char aText[] = ":ax";
	Inbox.Publish(7, aText, QmDescribeChatEmojis(aText), 10, 30);
	aText[1] = 'z';
	EXPECT_STREQ(Inbox.Message(7).m_aText, ":ax");
	EXPECT_EQ(Inbox.Message(7).m_Emoji.m_Single, EQmChatEmoji::LOVE);
	EXPECT_TRUE(Inbox.Message(7).Visible(29));
	EXPECT_FALSE(Inbox.Message(7).Visible(30));
	EXPECT_TRUE(Inbox.Candidates().contains(7));
	Inbox.Sleep(7);
	EXPECT_TRUE(Inbox.Candidates().empty());
	Inbox.Publish(7, "again", {}, 31, 80);
	EXPECT_TRUE(Inbox.Candidates().contains(7));
	EXPECT_EQ(Inbox.Message(7).m_Start, 31);
}

TEST(QmChatBubbleInbox, TypingAndSlotReusePreserveIdOrderAndDoNotResurrectMessages)
{
	CQmChatBubbleInbox Inbox;
	Inbox.Publish(-1, "server", {}, 1, 20);
	Inbox.Publish(MAX_CLIENTS, "invalid", {}, 1, 20);
	Inbox.Preview(3);
	Inbox.Publish(1, "first", {}, 1, 20);
	Inbox.Preview(1);
	int Count = 0;
	for(int Id : Inbox.Candidates())
	{
		EXPECT_EQ(Id, Count == 0 ? 1 : 3);
		Inbox.Sleep(Id);
		++Count;
	}
	EXPECT_EQ(Count, 2);
	Inbox.Clear(1);
	Inbox.Preview(1);
	EXPECT_FALSE(Inbox.Message(1).Visible(2));
	EXPECT_EQ(Inbox.Message(1).m_Expire, 0);
}
