#include <game/client/QmUi/QmIslandMessage.h>
#include <game/client/components/qmclient/island_messages/message_state.h>

#include <gtest/gtest.h>

#include <string>

namespace
{
	using namespace QmIslandMessages;
	constexpr SOptions ALL{true, true, true, true, false};
	constexpr int64_t FREQUENCY = 1000;

	TEST(QmIslandMessages, ReplacementRestartsSevenSecondsWithoutReplayingOldMessages)
	{
		CSlot Slot;
		Slot.Post(ALL, EKind::RESTORABLE, 1000, 3);
		EXPECT_EQ(Slot.Current(ALL, 7999, FREQUENCY).m_Number, 3);
		Slot.Post(ALL, EKind::HIGHLIGHT_SAVED, 7999);
		const auto &Current = Slot.Current(ALL, 8000, FREQUENCY);
		EXPECT_EQ(Current.m_Kind, EKind::HIGHLIGHT_SAVED);
		EXPECT_EQ(Current.m_Start, 7999);
		EXPECT_EQ(Current.m_VisibleSince, 1000);
		EXPECT_EQ(Current.m_Number, 0);
		EXPECT_EQ(Slot.Current(ALL, 14998, FREQUENCY).m_Kind, EKind::HIGHLIGHT_SAVED);
		EXPECT_EQ(Slot.Current(ALL, 14999, FREQUENCY).m_Kind, EKind::NONE);
		EXPECT_EQ(Slot.Current(ALL, 16000, FREQUENCY).m_Kind, EKind::NONE);
	}

	TEST(QmIslandMessages, OnlyEnabledSourcesCanTakeOverTheIsland)
	{
		CSlot Slot;
		SOptions Settings{true, true, false, false, false};
		Slot.Post(Settings, EKind::SAVED, 10, 0, "abc");
		EXPECT_FALSE(Slot.Post(Settings, EKind::QQ, 11, 0, "private"));
		EXPECT_FALSE(Slot.ObserveLast(Settings, true, 12));
		EXPECT_STREQ(Slot.Current(Settings, 13, FREQUENCY).m_aDetail, "abc");
		Settings.m_Saves = false;
		EXPECT_EQ(Slot.Current(Settings, 14, FREQUENCY).m_Kind, EKind::NONE);
		EXPECT_EQ(Slot.Current(ALL, 15, FREQUENCY).m_Kind, EKind::NONE);
		EXPECT_FALSE(Slot.Post(Settings, EKind::RESTORED, 16));
		EXPECT_TRUE(Slot.Post(Settings, EKind::HIGHLIGHT_FAILED, 17));
		Settings.m_Highlights = false;
		EXPECT_EQ(Slot.Current(Settings, 18, FREQUENCY).m_Kind, EKind::NONE);
	}

	TEST(QmIslandMessages, OnlyTheLastUnfrozenLocalPlayerQualifies)
	{
		EXPECT_TRUE(IsLastPlayer(true, false, 2, 1));
		EXPECT_TRUE(IsLastPlayer(true, false, 5, 4));
		EXPECT_FALSE(IsLastPlayer(true, true, 5, 4));
		EXPECT_FALSE(IsLastPlayer(false, false, 5, 4));
		EXPECT_FALSE(IsLastPlayer(true, false, 1, 0));
		EXPECT_FALSE(IsLastPlayer(true, false, 3, 1));
		EXPECT_FALSE(IsLastPlayer(true, false, 3, 3));
	}

	TEST(QmIslandMessages, LastIsAnEdgeEvenAfterTimeoutOrReplacement)
	{
		CSlot Slot;
		EXPECT_TRUE(Slot.ObserveLast(ALL, true, 0));
		EXPECT_FALSE(Slot.ObserveLast(ALL, true, 6999));
		EXPECT_EQ(Slot.Current(ALL, 7000, FREQUENCY).m_Kind, EKind::NONE);
		EXPECT_FALSE(Slot.ObserveLast(ALL, true, 7001));
		EXPECT_FALSE(Slot.ObserveLast(ALL, false, 7002));
		EXPECT_TRUE(Slot.ObserveLast(ALL, true, 7003));
		Slot.Post(ALL, EKind::RESTORING, 7004, 2);
		EXPECT_FALSE(Slot.ObserveLast(ALL, true, 7005));
		EXPECT_EQ(Slot.Current(ALL, 7006, FREQUENCY).m_Kind, EKind::RESTORING);
		Slot = {};
		EXPECT_TRUE(Slot.ObserveLast(ALL, true, 7007));
	}

	TEST(QmIslandMessages, PrivacyRemovesBothActiveAndIncomingDetailsPermanently)
	{
		SOptions Private = ALL;
		Private.m_Streamer = true;
		for(const EKind Kind : {EKind::SAVED, EKind::QQ})
		{
			CSlot Slot;
			Slot.Post(ALL, Kind, 5, 0, "secret");
			EXPECT_STREQ(Slot.Current(ALL, 6, FREQUENCY).m_aDetail, "secret");
			const auto &Hidden = Slot.Current(Private, 7, FREQUENCY);
			EXPECT_EQ(Hidden.m_Kind, Kind);
			EXPECT_STREQ(Hidden.m_aDetail, "");
			EXPECT_STREQ(Slot.Current(ALL, 8, FREQUENCY).m_aDetail, "");
			EXPECT_EQ(Slot.Current(ALL, 7005, FREQUENCY).m_Kind, EKind::NONE);
			Slot.Post(Private, Kind, 7006, 0, "other secret");
			EXPECT_STREQ(Slot.Current(ALL, 7007, FREQUENCY).m_aDetail, "");
			Slot.Post(ALL, Kind, 7008, 0, "fresh");
			EXPECT_STREQ(Slot.Current(ALL, 7009, FREQUENCY).m_aDetail, "fresh");
		}
	}

	TEST(QmIslandMessages, RestoreStateNeverCarriesCodesOrReportsPrematureSuccess)
	{
		CSlot Slot;
		Slot.Post(ALL, EKind::SAVED, 100, 0, "code");
		Slot.Post(ALL, EKind::RESTORABLE, 110, 4);
		EXPECT_STREQ(Slot.Current(ALL, 111, FREQUENCY).m_aDetail, "");
		Slot.Post(ALL, EKind::RESTORING, 121, 2, "code");
		const auto &Loading = Slot.Current(ALL, 124, FREQUENCY);
		EXPECT_EQ(Loading.m_Kind, EKind::RESTORING);
		EXPECT_EQ(Loading.m_Number, 2);
		EXPECT_STREQ(Loading.m_aDetail, "");
		EXPECT_EQ(Slot.Current(ALL, 7121, FREQUENCY).m_Kind, EKind::NONE);
		Slot.Post(ALL, EKind::RESTORE_FAILED, 8000);
		EXPECT_EQ(Slot.Current(ALL, 8001, FREQUENCY).m_Kind, EKind::RESTORE_FAILED);
	}

	TEST(QmIslandMessages, BackwardOrInvalidClockNeverResurrectsDetails)
	{
		CSlot Slot;
		Slot.Post(ALL, EKind::QQ, 10, 0, "secret");
		EXPECT_EQ(Slot.Current(ALL, 9, FREQUENCY).m_Kind, EKind::NONE);
		EXPECT_STREQ(Slot.Current(ALL, 11, FREQUENCY).m_aDetail, "");
		Slot.Post(ALL, EKind::SAVED, 12, 0, "secret");
		EXPECT_EQ(Slot.Current(ALL, 13, 0).m_Kind, EKind::NONE);
	}

	TEST(QmIslandQq, OnlyExactApplicationIdsAreAccepted)
	{
		EXPECT_TRUE(IsQqApp(L"QQ"));
		EXPECT_TRUE(IsQqApp(L"qQ"));
		EXPECT_FALSE(IsQqApp(L""));
		EXPECT_FALSE(IsQqApp(L"QQMusic"));
		EXPECT_FALSE(IsQqApp(L"QQ Browser"));
		EXPECT_FALSE(IsQqApp(L"not.QQ"));
	}

	TEST(QmIslandQq, PreviewUsesOnlyAvailableFieldsAndStaysOnOneLine)
	{
		SQqPreview Preview;
		Preview.Set(" AAA ", "你在\r\n干嘛呢 \t ");
		EXPECT_STREQ(Preview.m_aText, "AAA: 你在 干嘛呢");
		Preview.Set("QQ", "刚刚发来一张图片");
		EXPECT_STREQ(Preview.m_aText, "刚刚发来一张图片");
		Preview.Set("AAA", "");
		EXPECT_STREQ(Preview.m_aText, "AAA");
		Preview.Set("AAA", "AAA");
		EXPECT_STREQ(Preview.m_aText, "AAA");
		Preview.Set("QQ", "\n");
		EXPECT_STREQ(Preview.m_aText, "");
	}

	TEST(QmIslandQq, LongMultibyteTextIsTruncatedOnACharacterBoundary)
	{
		std::string Long;
		for(int i = 0; i < 300; ++i)
			Long += "猫";
		SQqPreview Preview;
		Preview.Set(Long.c_str(), Long.c_str());
		EXPECT_TRUE(str_utf8_check(Preview.m_aText));
		EXPECT_NE(str_find(Preview.m_aText, ": "), nullptr);
		EXPECT_LT((size_t)str_length(Preview.m_aText), sizeof(Preview.m_aText));
	}

	TEST(QmIslandQq, FirstReadAndUnorderedFallbackScansNeverReplayHistory)
	{
		SToastCursor Cursor;
		Cursor.Start(100);
		EXPECT_FALSE(Cursor.Consider(99, 1));
		EXPECT_FALSE(Cursor.Consider(100, 2));
		EXPECT_TRUE(Cursor.Consider(104, 4));
		EXPECT_FALSE(Cursor.Consider(102, 3));
		EXPECT_FALSE(Cursor.Consider(104, 4));
		EXPECT_TRUE(Cursor.Consider(104, 5));
		EXPECT_TRUE(Cursor.Consider(105, 1));
		EXPECT_EQ(Cursor.m_Id, 1u);
	}

	TEST(QmIslandQq, DelayedWorkerCannotOverwriteANewerGameEvent)
	{
		SToastCursor Main;
		Main.Start(10);
		SToastCursor Worker = Main;
		ASSERT_TRUE(Worker.Consider(20, 7));
		Main.Start(30);
		EXPECT_FALSE(Main.Consider(Worker.m_Created, Worker.m_Id));
		EXPECT_TRUE(Main.Consider(31, 8));
	}

	TEST(QmIslandMessageLayout, FollowsBothMainEdgesAtEveryWidth)
	{
		for(const auto &Main : {CUIRect{405.0f, 38.0f, 85.0f, 17.0f}, CUIRect{-4.0f, 5.0f, 38.5f, 11.2f}, CUIRect{25.5f, 15.0f, 263.0f, 24.0f}})
		{
			const auto Panel = QmIslandMessagePanel(Main, 300.0f);
			EXPECT_FLOAT_EQ(Panel.x, Main.x);
			EXPECT_FLOAT_EQ(Panel.w, Main.w);
			EXPECT_FLOAT_EQ(Panel.y, Main.y + Main.h + 3.5f);
		}
	}

	TEST(QmIslandMessageLayout, PracticeAvoidsBothIslandsNearBottom)
	{
		for(const float Top : {5.0f, 260.0f, 280.0f})
		{
			const CUIRect Main{40.0f, Top, 90.0f, 18.0f};
			const auto Panel = QmIslandMessagePanel(Main, 300.0f);
			const auto Group = QmIslandPracticeAnchor(Main, Panel);
			const float PracticeY = QmIslandAttachmentY(Group, 13.3f, 300.0f);
			EXPECT_TRUE(Panel.y > Main.y + Main.h || Panel.y + Panel.h < Main.y);
			EXPECT_TRUE(PracticeY > Main.y + Main.h || PracticeY + 13.3f < Main.y);
			EXPECT_TRUE(PracticeY > Panel.y + Panel.h || PracticeY + 13.3f < Panel.y);
			EXPECT_GE(PracticeY, 0.0f);
			EXPECT_LE(PracticeY + 13.3f, 300.0f);
		}
	}

	TEST(QmIslandMessageLayout, CollapsedMainDoesNotCreateAnOversizedPanel)
	{
		const auto Panel = QmIslandMessagePanel({}, 4.0f);
		EXPECT_FLOAT_EQ(Panel.w, 0.0f);
		EXPECT_GE(Panel.y, 0.0f);
		EXPECT_LE(Panel.y + Panel.h, 4.0f);
	}
}
