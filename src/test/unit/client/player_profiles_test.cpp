#include <game/client/components/qmclient/skin_queue_roster.h>
#include <game/client/player_directory.h>

#include <gtest/gtest.h>

TEST(PlayerProfiles, RawRecordsKeepTheirOwnFlagsAcrossSnapshotStorageChanges)
{
	CPlayerDirectory Directory;
	CNetObj_ClientInfo First{};
	First.m_aName[0] = 1;
	const auto Copy = First;
	int Decodes = 0;
	auto Decode = [&] {
		++Decodes;
		return CPlayerDirectory::SProfileFlags{scoreboard_client_marker::EMarker::QM, true, true, true};
	};
	const CPlayerDirectory::SProfileContext Context{-1, false, true};
	Directory.PublishProfile(0, First, Context, Decode);
	const auto Revision = Directory.AppearanceRevision();
	First.m_aName[0] = 7;
	const auto &Flags = Directory.PublishProfile(0, Copy, Context, Decode);
	EXPECT_TRUE(Flags.m_NameValid);
	EXPECT_TRUE(Flags.m_PublicSignal);
	EXPECT_TRUE(Flags.m_AnnouncesQm);
	EXPECT_EQ(Flags.m_Marker, scoreboard_client_marker::EMarker::QM);
	EXPECT_EQ(Directory.AppearanceRevision(), Revision);
	EXPECT_EQ(Decodes, 1);
	Directory.PublishProfile(0, First, Context, Decode);
	Directory.PublishProfile(1, First, Context, Decode);
	EXPECT_EQ(Decodes, 3);
}

TEST(PlayerProfiles, ConnectionRuleSkinMessageAndSlotReuseInvalidateIndependently)
{
	CPlayerDirectory Directory;
	CNetObj_ClientInfo Info{};
	int Count = 0;
	const auto Publish = [&](CPlayerDirectory::SProfileContext Context) {
		Directory.PublishProfile(8, Info, Context, [&] {
			++Count;
			return CPlayerDirectory::SProfileFlags{};
		});
	};
	Publish({0, true, true});
	Publish({1, true, true});
	Publish({1, false, true});
	Publish({1, false, false});
	EXPECT_EQ(Count, 4);
	Directory.InvalidateProfile(6);
	Publish({1, false, false});
	EXPECT_EQ(Count, 4);
	Directory.InvalidateProfile(8);
	Publish({1, false, false});
	EXPECT_EQ(Count, 5);
	Info.m_ColorFeet = 1;
	Publish({1, false, false});
	EXPECT_EQ(Count, 6);
}

TEST(SkinQueueRoster, OneOrderedRosterFeedsBothQueuesWithoutSharingSelection)
{
	using ESync = CQmSkinQueueRoster::ESync;
	CQmSkinQueueRoster Roster;
	std::vector<CQmSkinQueueEntry> vServer, vMain, vDummy;
	CQmSkinQueueEntry A, B;
	A.m_SkinName = B.m_SkinName = "standard";
	A.m_HasSixup = B.m_HasSixup = true;
	B.m_aSixupSkinPartColors[0] = 1;
	int Builds = 0;
	auto Key = CQmSkinQueueRoster::SKey{1, 3, 7, 0};
	const auto Collect = [&](auto Add) {
		++Builds;
		Add(A);
		Add(B);
		Add(A);
	};
	Roster.Publish(Key, vServer, Collect);
	int Main = 0, Dummy = 0;
	EXPECT_EQ(Roster.Sync(0, vServer, vMain, Main), ESync::APPLY_FIRST);
	Roster.Publish(Key, vServer, Collect);
	EXPECT_EQ(Roster.Sync(1, vServer, vDummy, Dummy), ESync::APPLY_FIRST);
	ASSERT_EQ(vMain, (std::vector<CQmSkinQueueEntry>{A, B}));
	ASSERT_EQ(vMain, vDummy);
	EXPECT_EQ(Builds, 1);
	Dummy = 1;
	++Key.m_AppearanceRevision;
	Roster.Publish(Key, vServer, [&](auto Add) { Add(B); });
	EXPECT_EQ(Roster.Sync(0, vServer, vMain, Main), ESync::APPLY_FIRST);
	EXPECT_EQ(Roster.Sync(1, vServer, vDummy, Dummy), ESync::UPDATED);
	EXPECT_EQ(Main, 0);
	EXPECT_EQ(Dummy, 0);
	ASSERT_EQ(vDummy.size(), 1u);
	EXPECT_EQ(vDummy[0], B);
}

TEST(SkinQueueRoster, ReconnectAndManualEditDoNotReuseAnUnrelatedQueue)
{
	using ESync = CQmSkinQueueRoster::ESync;
	CQmSkinQueueRoster Roster;
	std::vector<CQmSkinQueueEntry> vServer, vPlaying;
	int Index = 0;
	int Builds = 0;
	auto Key = CQmSkinQueueRoster::SKey{42, 0, 1, 0};
	const auto Collect = [&](auto Add) {
		++Builds;
		CQmSkinQueueEntry Entry;
		Entry.m_SkinName = "limekitty";
		Add(Entry);
	};
	Roster.Publish(Key, vServer, Collect);
	EXPECT_EQ(Roster.Sync(0, vServer, vPlaying, Index), ESync::APPLY_FIRST);
	vPlaying.clear();
	Roster.Edited(0);
	Roster.Publish(Key, vServer, Collect);
	EXPECT_EQ(Roster.Sync(0, vServer, vPlaying, Index), ESync::APPLY_FIRST);
	EXPECT_EQ(Builds, 1);
	Key.m_SixupConnection = 1;
	Roster.Publish(Key, vServer, Collect);
	Key.m_DummyId = 5;
	Roster.Publish(Key, vServer, Collect);
	EXPECT_EQ(Builds, 3);
	Roster.Invalidate();
	Roster.Publish(Key, vServer, [](auto) {});
	EXPECT_EQ(Roster.Sync(0, vServer, vPlaying, Index), ESync::UPDATED);
	EXPECT_TRUE(vPlaying.empty());
}
