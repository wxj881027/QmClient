#include <game/client/QmUi/QmIslandMessage.h>
#include <game/client/components/qmclient/island_messages/message_state.h>
#include <game/client/components/qmclient/island_messages/qq_notifications.h>

#include <gtest/gtest.h>
#include <test/support/job_wait.h>

#include <atomic>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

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
		// A 未冻结，F 已冻结，- 不在场或不属于本队。
		const auto Last = [](std::string_view Team, int Local) {
			CClientIdSet Players;
			for(int Id = 0; Id < static_cast<int>(Team.size()); ++Id)
				if(Team[Id] != '-')
					Players.insert(Id);
			return IsLastPlayer(Local, Players, [](int) { return true; }, [&](int Id) { return Team[Id] == 'F'; });
		};
		EXPECT_TRUE(Last("AF", 0));
		EXPECT_TRUE(Last("F-FFA-F", 4));
		EXPECT_FALSE(Last("FFFFA", 0));
		EXPECT_FALSE(Last("FF-FF", 2));
		EXPECT_FALSE(Last("--A-", 2));
		EXPECT_FALSE(Last("AFA", 0));
		EXPECT_FALSE(Last("FFF", 2));
	}

	TEST(QmIslandMessages, FrozenLocalAndFirstOtherActivePlayerStopFurtherLookups)
	{
		int Lookups = 0;
		const auto InTeam = [&](int) {
			++Lookups;
			return true;
		};
		CClientIdSet Players;
		Players.insert(7);
		Players.insert(MAX_CLIENTS - 1);
		EXPECT_FALSE(IsLastPlayer(-1, Players, InTeam, [](int) { return false; }));
		EXPECT_FALSE(IsLastPlayer(MAX_CLIENTS, Players, InTeam, [](int) { return false; }));
		EXPECT_FALSE(IsLastPlayer(6, Players, InTeam, [](int) { return false; }));
		EXPECT_EQ(Lookups, 0);
		EXPECT_FALSE(IsLastPlayer(7, Players, InTeam, [](int Id) { return Id == 7; }));
		EXPECT_EQ(Lookups, 1);
		Lookups = 0;
		EXPECT_FALSE(IsLastPlayer(7, Players, InTeam, [](int) { return false; }));
		EXPECT_EQ(Lookups, 2);
	}

	TEST(QmIslandMessages, EmptySlotStillObservesLastUntilTheAlertIsRearmed)
	{
		CSlot Slot;
		ASSERT_NE(Slot.IdleMessage(), nullptr);
		EXPECT_EQ(Slot.IdleMessage()->m_Kind, EKind::NONE);
		ASSERT_TRUE(Slot.ObserveLast(ALL, true, 10));
		EXPECT_EQ(Slot.IdleMessage(), nullptr);
		EXPECT_EQ(Slot.Current(ALL, 7010, FREQUENCY).m_Kind, EKind::NONE);
		EXPECT_EQ(Slot.IdleMessage(), nullptr);
		EXPECT_FALSE(Slot.ObserveLast(ALL, true, 7011));

		auto Disabled = ALL;
		Disabled.m_Last = false;
		Slot.Current(Disabled, 7012, FREQUENCY);
		EXPECT_NE(Slot.IdleMessage(), nullptr);
		EXPECT_TRUE(Slot.ObserveLast(ALL, true, 7013));
	}

	TEST(QmIslandMessages, NewPrivateDetailImmediatelyLeavesIdleAndExpiresWithoutResidue)
	{
		CSlot Slot;
		ASSERT_TRUE(Slot.Post(ALL, EKind::SAVED, 10, 0, "private"));
		EXPECT_EQ(Slot.IdleMessage(), nullptr);
		EXPECT_STREQ(Slot.Current(ALL, 10, FREQUENCY).m_aDetail, "private");
		Slot.Current(ALL, 7010, FREQUENCY);
		ASSERT_NE(Slot.IdleMessage(), nullptr);
		EXPECT_STREQ(Slot.IdleMessage()->m_aDetail, "");
	}

	TEST(QmIslandMessages, LeavingGoresClearsOnlyTheLastPlayerAlertAndRearmsItsEdge)
	{
		CSlot Slot;
		auto OutsideGores = ALL;
		OutsideGores.m_Last = false;
		ASSERT_TRUE(Slot.ObserveLast(ALL, true, 0));
		EXPECT_EQ(Slot.Current(OutsideGores, 1, FREQUENCY).m_Kind, EKind::NONE);
		EXPECT_FALSE(Slot.ObserveLast(OutsideGores, true, 2));
		EXPECT_TRUE(Slot.Post(OutsideGores, EKind::SAVED, 3));
		EXPECT_FALSE(Slot.ObserveLast(OutsideGores, true, 4));
		EXPECT_EQ(Slot.Current(OutsideGores, 5, FREQUENCY).m_Kind, EKind::SAVED);
		EXPECT_TRUE(Slot.ObserveLast(ALL, true, 6));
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

	TEST(QmIslandQq, UnreadableAndUnrelatedToastsDoNotAdvanceTheQqCursor)
	{
		SToastCursor Cursor;
		Cursor.Start(100);
		int IdReads = 0;
		const auto ReadId = [&] { ++IdReads; return 2u; };
		int Lookups = 0;
		const auto IsQq = [&] { ++Lookups; return true; };
		EXPECT_FALSE(ConsiderQqToast(Cursor, 99, ReadId, IsQq));
		EXPECT_FALSE(ConsiderQqToast(Cursor, 100, ReadId, IsQq));
		EXPECT_EQ(IdReads, 0);
		EXPECT_EQ(Lookups, 0);
		EXPECT_FALSE(ConsiderQqToast(Cursor, 105, ReadId, [] { return false; }));
		EXPECT_THROW(ConsiderQqToast(Cursor, 106, ReadId, []() -> bool { throw std::runtime_error("unavailable"); }), std::runtime_error);
		EXPECT_TRUE(ConsiderQqToast(Cursor, 104, ReadId, IsQq));
		EXPECT_FALSE(ConsiderQqToast(Cursor, 104, ReadId, IsQq));
		EXPECT_TRUE(ConsiderQqToast(Cursor, 104, [] { return 3u; }, IsQq));
		EXPECT_EQ(IdReads, 4);
		EXPECT_EQ(Lookups, 2);
		EXPECT_EQ(Cursor.m_Created, 104);
		EXPECT_EQ(Cursor.m_Id, 3u);
	}

	TEST(QmIslandQq, FailedIdReadKeepsTheCursorAvailableForTheNextNotification)
	{
		SToastCursor Cursor;
		Cursor.Start(100);
		const auto Unavailable = []() -> uint32_t { throw std::runtime_error("revoked"); };
		EXPECT_THROW(ConsiderQqToast(Cursor, 103, Unavailable, [] { return true; }), std::runtime_error);
		EXPECT_TRUE(ConsiderQqToast(Cursor, 102, [] { return 7u; }, [] { return true; }));
	}

	TEST(QmIslandQq, SlowPollingIsBoundedFromDispatchAndFastReadsRecover)
	{
		CQqReadSchedule Schedule;
		std::atomic_bool Dirty{true};
		const auto Poll = [&](int64_t Now) { return Schedule.TryBegin(Now, FREQUENCY, false, Dirty); };
		ASSERT_TRUE(Poll(1000));
		Schedule.Complete(50, FREQUENCY);
		EXPECT_FALSE(Poll(2999));
		ASSERT_TRUE(Poll(3000));
		Schedule.Complete(1000, FREQUENCY);
		EXPECT_FALSE(Poll(8999));
		ASSERT_TRUE(Poll(9000));
		Schedule.Complete(2500, FREQUENCY);
		EXPECT_FALSE(Poll(18999));
		ASSERT_TRUE(Poll(19000));
		Schedule.Complete(10, FREQUENCY);
		EXPECT_FALSE(Poll(20999));
		EXPECT_TRUE(Poll(21000));
	}

	TEST(QmIslandQq, EventAndFailedQueueRetryKeepTheQuarterSecondCooldown)
	{
		CQqReadSchedule Schedule;
		std::atomic_bool Dirty{true};
		const auto Check = [&](int64_t Now) { return Schedule.TryBegin(Now, FREQUENCY, true, Dirty); };
		ASSERT_TRUE(Check(1000));
		Schedule.Complete(20, FREQUENCY);
		EXPECT_FALSE(Check(10999));
		ASSERT_TRUE(Check(11000));
		Schedule.Complete(1800, FREQUENCY);
		Dirty.store(true);
		ASSERT_TRUE(Check(12801));
		Dirty.store(true);
		EXPECT_FALSE(Check(13050));
		EXPECT_TRUE(Dirty.load());
		EXPECT_TRUE(Check(13051));
		EXPECT_FALSE(Dirty.load());
	}

	TEST(QmIslandQq, AccessPollQueuesOnceAndOnlyPublishesCompletedChecks)
	{
		using EAccess = CQqNotifications::EAccess;
		CQqAccessPoll Poll;
		std::shared_ptr<IJob> pQueued;
		int Attempts = 0;
		const auto Submit = [&](const std::shared_ptr<IJob> &pJob) {
			++Attempts;
			pQueued = pJob;
			return true;
		};
		const auto Allowed = [] { return EAccess::ALLOWED; };
		const auto Denied = [] { return EAccess::DENIED; };
		EXPECT_FALSE(Poll.Update(100, FREQUENCY, Allowed, Submit));
		ASSERT_NE(pQueued, nullptr);
		EXPECT_FALSE(Poll.Update(101, FREQUENCY, Denied, Submit));
		EXPECT_EQ(Attempts, 1);

		CJobPool Pool;
		ASSERT_TRUE(Pool.TryInit(1));
		ASSERT_TRUE(Pool.TryAdd(pQueued));
		ASSERT_TRUE(WaitForJobFinished(*pQueued));
		EXPECT_EQ(Poll.Update(110, FREQUENCY, Denied, Submit), EAccess::ALLOWED);
		EXPECT_FALSE(Poll.Update(3099, FREQUENCY, Denied, Submit));
		EXPECT_EQ(Attempts, 1);
		EXPECT_FALSE(Poll.Update(3100, FREQUENCY, Denied, Submit));
		ASSERT_EQ(Attempts, 2);
		ASSERT_TRUE(Pool.TryAdd(pQueued));
		ASSERT_TRUE(WaitForJobFinished(*pQueued));
		EXPECT_EQ(Poll.Update(3110, FREQUENCY, Denied, Submit), EAccess::DENIED);
	}

	TEST(QmIslandQq, ManualAccessChangeDiscardsOldPermissionAndRestartsImmediately)
	{
		using EAccess = CQqNotifications::EAccess;
		CQqAccessPoll Poll;
		std::shared_ptr<IJob> pOld;
		const auto Submit = [&](const std::shared_ptr<IJob> &pJob) {
			pOld = pJob;
			return true;
		};
		EXPECT_FALSE(Poll.Update(10, FREQUENCY, [] { return EAccess::ALLOWED; }, Submit));
		ASSERT_NE(pOld, nullptr);
		Poll.Reset();
		EXPECT_EQ(pOld->State(), IJob::STATE_ABORTED);
		EXPECT_EQ(Poll.Update(11, FREQUENCY, [] { return EAccess::ALLOWED; }, [](const auto &) { return false; }), EAccess::UNAVAILABLE);
	}

	TEST(QmIslandQq, OverdueAccessCheckCannotRestorePermissionOrAccumulateMoreJobs)
	{
		using EAccess = CQqNotifications::EAccess;
		CQqAccessPoll Poll;
		std::shared_ptr<IJob> pQueued;
		int Attempts = 0;
		const auto Submit = [&](const std::shared_ptr<IJob> &pJob) {
			++Attempts;
			pQueued = pJob;
			return true;
		};
		const auto Allowed = [] { return EAccess::ALLOWED; };
		EXPECT_FALSE(Poll.Update(0, FREQUENCY, Allowed, Submit));
		ASSERT_NE(pQueued, nullptr);
		EXPECT_EQ(Poll.Update(3000, FREQUENCY, Allowed, Submit), EAccess::UNAVAILABLE);
		EXPECT_EQ(Attempts, 1);

		CJobPool Pool;
		ASSERT_TRUE(Pool.TryInit(1));
		ASSERT_TRUE(Pool.TryAdd(pQueued));
		ASSERT_TRUE(WaitForJobFinished(*pQueued));
		EXPECT_EQ(Poll.Update(3001, FREQUENCY, Allowed, Submit), EAccess::UNAVAILABLE);
		EXPECT_FALSE(Poll.Update(3002, FREQUENCY, Allowed, Submit));
		EXPECT_EQ(Attempts, 2);
	}

	TEST(QmIslandQq, RefusedAccessJobFailsClosedAndRetriesWithoutSpinning)
	{
		using EAccess = CQqNotifications::EAccess;
		CQqAccessPoll Poll;
		int Attempts = 0;
		const auto Refuse = [&](const auto &) {
			++Attempts;
			return false;
		};
		const auto Allowed = [] { return EAccess::ALLOWED; };
		EXPECT_EQ(Poll.Update(0, FREQUENCY, Allowed, Refuse), EAccess::UNAVAILABLE);
		EXPECT_FALSE(Poll.Update(1, FREQUENCY, Allowed, Refuse));
		EXPECT_EQ(Attempts, 1);
		EXPECT_EQ(Poll.Update(3000, FREQUENCY, Allowed, Refuse), EAccess::UNAVAILABLE);
		EXPECT_EQ(Attempts, 2);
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

	TEST(QmIslandMessageMotion, EverySourceSeparatesAndReturnsAlongTheSamePathWithinSevenSeconds)
	{
		for(const auto Kind : {EKind::SAVED, EKind::RESTORED, EKind::HIGHLIGHT_SAVED, EKind::LAST, EKind::QQ})
			for(const float Y : {8.0f, 280.0f})
			{
				const CUIRect Main{120, Y, 105, 14};
				const auto Rest = QmIslandMessagePanel(Main, 300);
				CSlot Slot;
				Slot.Post(ALL, Kind, 100);
				SQmIslandMessageMotion Motion;
				const auto At = [&](int64_t Now) {
					Motion.Update(Slot.Current(ALL, Now, FREQUENCY), Now, FREQUENCY, 2);
					return Motion.Layout(Main, 300);
				};
				EXPECT_FLOAT_EQ(At(100).m_Rect.w, 0.0f);
				const auto Enter = At(230);
				EXPECT_GT(Enter.m_Rect.w, 0.0f);
				EXPECT_LT(Enter.m_Rect.w, Rest.w);
				EXPECT_GT(Enter.m_SmoothUnion, 0.0f);
				EXPECT_LT(std::abs(Enter.m_Rect.Center().y - Main.Center().y), std::abs(Rest.Center().y - Main.Center().y));
				const auto Open = At(3100);
				EXPECT_FLOAT_EQ(Open.m_Rect.x, Rest.x);
				EXPECT_FLOAT_EQ(Open.m_Rect.y, Rest.y);
				EXPECT_FLOAT_EQ(Open.m_Rect.w, Rest.w);
				EXPECT_FLOAT_EQ(Open.m_ContentAlpha, 1.0f);
				const auto Exit = At(7010);
				EXPECT_LT(Exit.m_Rect.w, Rest.w);
				EXPECT_GT(Exit.m_SmoothUnion, 0.0f);
				EXPECT_LT(Exit.m_ContentAlpha, 1.0f);
				EXPECT_FLOAT_EQ(At(7100).m_Rect.w, 0.0f);
			}
	}

	TEST(QmIslandMessageMotion, ReplacementDuringRetractionKeepsItsPositionThenExpands)
	{
		const CUIRect Main{120, 5, 105, 14};
		CSlot Slot;
		Slot.Post(ALL, EKind::QQ, 0);
		SQmIslandMessageMotion Motion;
		const auto At = [&](int64_t Now, int Level) {
			Motion.Update(Slot.Current(ALL, Now, FREQUENCY), Now, FREQUENCY, Level);
			return Motion.Layout(Main, 300);
		};
		const auto Before = At(6870, 2);
		Slot.Post(ALL, EKind::RESTORED, 6870);
		const auto After = At(6870, 2);
		// 替换时轮廓沿用原先的展开时刻，流光收到新通知的到达时刻。
		EXPECT_EQ(Motion.m_VisibleSince, 0);
		EXPECT_EQ(Motion.m_MessageStart, 6870);
		EXPECT_FLOAT_EQ(Before.m_Rect.w, After.m_Rect.w);
		EXPECT_FLOAT_EQ(Before.m_Rect.y, After.m_Rect.y);
		EXPECT_GT(At(7100, 2).m_Rect.w, After.m_Rect.w);
		EXPECT_FLOAT_EQ(At(7200, 0).m_Rect.w, Main.w);
		EXPECT_FLOAT_EQ(At(7201, 2).m_Rect.w, Main.w);
	}

	TEST(QmIslandMessageMotion, ReducedMotionFadesInPlaceAndEditorScaleKeepsEdgesAligned)
	{
		const CUIRect Main{60, 30, 120, 20};
		SQmIslandMessageMotion Motion;
		const SMessage Message{EKind::SAVED, 0, 0};
		Motion.Update(Message, 130, FREQUENCY, 1);
		const auto Fade = Motion.Layout(Main, 300);
		EXPECT_FLOAT_EQ(Fade.m_Rect.w, Main.w);
		EXPECT_GT(Fade.m_ContentAlpha, 0.0f);
		EXPECT_LT(Fade.m_ContentAlpha, 1.0f);
		Motion.Update(Message, 150, FREQUENCY, 0);
		const auto Card = Motion.Attachment(Main, 300, {10, 4, 60, 10}, Main);
		EXPECT_FLOAT_EQ(Card.m_Rect.x, 10.0f);
		EXPECT_FLOAT_EQ(Card.m_Rect.w, 60.0f);
		EXPECT_FLOAT_EQ(Card.m_Rect.y, 15.75f);
		EXPECT_FLOAT_EQ(Card.m_Rect.h, 5.6f);
	}
}
