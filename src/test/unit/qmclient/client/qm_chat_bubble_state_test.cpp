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
		bool CreateTextContainer(STextContainerIndex &Index, CTextCursor *, const char *)
		{
			Index.m_UseCount = std::make_shared<STextContainerUsages>();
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
		uint64_t GlyphAtlasRevision() const { return 7; }
	};
}

TEST(QmChatBubbleState, TypingAndReceivedMessagesCanShareTextButHaveDifferentEmojis)
{
	CQmChatBubbleState State;
	EXPECT_FALSE(State.NeedsFrame(false));
	EXPECT_TRUE(State.NeedsFrame(true));
	EXPECT_EQ(State.PrepareMessage(":ax", true, {}), 3u);
	EXPECT_EQ(State.m_CachedEmojiMessage.m_Single, EQmChatEmoji::LOVE);
	EXPECT_EQ(State.PrepareMessage(":ax", false, {}), 3u);
	EXPECT_EQ(State.m_CachedEmojiMessage.m_Single, EQmChatEmoji::NONE);
	EXPECT_EQ(State.PrepareMessage(":ax", true, {}), 3u);
	EXPECT_EQ(State.m_CachedEmojiMessage.m_Single, EQmChatEmoji::LOVE);
	EXPECT_TRUE(State.NeedsFrame(false));
	EXPECT_EQ(State.PrepareMessage(nullptr, false, {}), 3u);
	EXPECT_EQ(State.m_CachedEmojiMessage.m_Single, EQmChatEmoji::LOVE);
}

TEST(QmChatBubbleState, InputChangesAndFadeUseTheDisplayedUtf8Length)
{
	CQmChatBubbleState State;
	EXPECT_EQ(State.PrepareMessage("栖梦", true, {}), 2u);
	EXPECT_EQ(State.PrepareMessage("栖梦", true, {}), 2u);
	EXPECT_EQ(State.PrepareMessage("栖梦!", true, {}), 3u);
	EXPECT_EQ(State.PrepareMessage(nullptr, false, {}), 3u);
	const std::string LongText(sizeof(State.m_aCachedText) + 5, 'x');
	EXPECT_EQ(State.PrepareMessage(LongText.c_str(), true, {}), LongText.size());
	EXPECT_EQ(State.PrepareMessage(nullptr, false, {}), sizeof(State.m_aCachedText) - 1);
	SText Text;
	State.Reset(Text);
	EXPECT_FALSE(State.NeedsFrame(false));
	EXPECT_EQ(State.PrepareMessage("a", true, {}), 1u);
}

TEST(QmChatBubbleState, InvalidInitialMetricsRemainOwnedAndRetryable)
{
	SLayoutText Text;
	CQmChatBubbleState State;
	Text.m_Size.x = std::numeric_limits<float>::infinity();
	EXPECT_THROW(State.PrepareLayout(Text, 14, 230, "message"), std::length_error);
	EXPECT_FALSE(State.m_TextContainerIndex.Valid());
	EXPECT_TRUE(State.HasTextResources());
	EXPECT_TRUE(State.NeedsFrame(false));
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
