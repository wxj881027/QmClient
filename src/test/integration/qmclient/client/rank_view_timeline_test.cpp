#include <engine/storage.h>

#include <game/client/components/qmclient/rank_ghost_parse.h>
#include <game/client/components/qmclient/rank_view_timeline.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <initializer_list>
#include <map>
#include <string>
#include <vector>

using namespace qmclient::rank_ghost;

namespace
{
	void AppendInt(std::string &Data, int32_t Value)
	{
		Data.append(reinterpret_cast<const char *>(&Value), sizeof(Value));
	}
	// 独立构造现有磁盘协议：magic、事件段、开关段、消息段。
	std::string TimelineData(const std::vector<std::vector<int32_t>> &vEvents = {}, const std::vector<std::vector<int32_t>> &vSwitches = {}, const std::vector<std::vector<int32_t>> &vMessages = {}, const char *pMagic = "QMGHEVT3")
	{
		std::string Data(pMagic, 8);
		for(const auto *pSection : {&vEvents, &vSwitches, &vMessages})
		{
			AppendInt(Data, (int32_t)pSection->size());
			for(const auto &vRecord : *pSection)
				for(int32_t Value : vRecord)
					AppendInt(Data, Value);
		}
		return Data;
	}
	bool ReadData(const std::string &Data, SViewTimeline &Timeline)
	{
		CTestInfo Info;
		auto pStorage = Info.CreateTestStorage();
		if(!pStorage)
			return false;
		IOHANDLE File = pStorage->OpenFile("timeline.events", IOFLAG_WRITE, IStorage::TYPE_SAVE);
		if(!File)
			return false;
		const bool Written = io_write(File, Data.data(), (unsigned)Data.size()) == Data.size();
		io_close(File);
		if(!Written)
			return false;
		File = pStorage->OpenFile("timeline.events", IOFLAG_READ, IStorage::TYPE_SAVE);
		const bool Success = ReadViewTimeline(File, Timeline);
		if(File)
			io_close(File);
		return Success;
	}

	// 走生产写出函数落盘，再用生产读取函数读回：验证写读两侧的字节布局一致。
	bool WriteThenRead(const SViewTimeline &Timeline, SViewTimeline &Out)
	{
		CTestInfo Info;
		auto pStorage = Info.CreateTestStorage();
		if(!pStorage)
			return false;
		IOHANDLE File = pStorage->OpenFile("timeline.events", IOFLAG_WRITE, IStorage::TYPE_SAVE);
		if(!File)
			return false;
		const bool Written = WriteViewTimeline(File, Timeline);
		io_close(File);
		if(!Written)
			return false;
		File = pStorage->OpenFile("timeline.events", IOFLAG_READ, IStorage::TYPE_SAVE);
		const bool Success = ReadViewTimeline(File, Out);
		if(File)
			io_close(File);
		return Success;
	}
}

TEST(RankViewTimeline, ReadsValidEventSwitchAndMessageSections)
{
	SViewTimeline Timeline;
	ASSERT_TRUE(ReadData(TimelineData({{3, NETEVENTTYPE_DEATH, 100, 200, MAX_CLIENTS - 1}}, {{4, 255, 3, 1, 0, 0, 0, 0, 0, 0, 0}}, {{5, 0, MAX_CLIENTS - 1, 1000, 0, 0, 0}}), Timeline));
	ASSERT_EQ(Timeline.m_vEvents.size(), 1u);
	EXPECT_EQ(Timeline.m_vEvents[0].m_aData[2], MAX_CLIENTS - 1);
	ASSERT_EQ(Timeline.m_vSwitchStates.size(), 1u);
	EXPECT_EQ(Timeline.m_vSwitchStates[0].m_HighestSwitchNumber, 255);
	EXPECT_EQ(Timeline.m_vSwitchStates[0].m_Team, 3);
	ASSERT_EQ(Timeline.m_vMessages.size(), 1u);
	EXPECT_EQ(Timeline.m_vMessages[0].m_Type, EViewMessageType::RACE_FINISH);
}

// 旧 QMGHEVT2 的开关段没有队伍字段。练习组没有源 demo 可重建，
// 读取必须继续成功，并把队伍交给回放阶段回落到查看者当前队伍。
TEST(RankViewTimeline, ReadsLegacyV2SwitchSectionWithoutTeam)
{
	SViewTimeline Timeline;
	ASSERT_TRUE(ReadData(TimelineData({}, {{4, 255, 1, 0, 0, 0, 0, 0, 0, 0}}, {}, "QMGHEVT2"), Timeline));
	ASSERT_EQ(Timeline.m_vSwitchStates.size(), 1u);
	EXPECT_EQ(Timeline.m_vSwitchStates[0].m_Team, -1);
	EXPECT_EQ(Timeline.m_vSwitchStates[0].m_aStatus[0], 1u);
}

TEST(RankViewTimeline, RecordedSwitchTeamWinsOverViewerTeam)
{
	EXPECT_EQ(ResolveViewSwitchTeam(5, 2), 5);
	EXPECT_EQ(ResolveViewSwitchTeam(-1, 2), 2);
	EXPECT_EQ(ResolveViewSwitchTeam(NUM_DDRACE_TEAMS + 10, -1), TEAM_FLOCK);
}

TEST(RankViewTimeline, RejectsHugeCountInShortFileAndClearsPreviouslyLoadedState)
{
	SViewTimeline Timeline;
	ASSERT_TRUE(ReadData(TimelineData({{1, NETEVENTTYPE_SPAWN, 0, 0, 0}}), Timeline));
	std::string Data("QMGHEVT3", 8);
	AppendInt(Data, -1);
	EXPECT_FALSE(ReadData(Data, Timeline));
	EXPECT_TRUE(Timeline.m_vEvents.empty());
	EXPECT_TRUE(Timeline.m_vSwitchStates.empty());
	EXPECT_TRUE(Timeline.m_vMessages.empty());
	EXPECT_TRUE(ReadData(TimelineData(), Timeline));
}

TEST(RankViewTimeline, RejectsDeathClientIdOutsideClientArray)
{
	SViewTimeline Timeline;
	EXPECT_FALSE(ReadData(TimelineData({{1, NETEVENTTYPE_DEATH, 0, 0, -1}}), Timeline));
	EXPECT_FALSE(ReadData(TimelineData({{1, NETEVENTTYPE_DEATH, 0, 0, MAX_CLIENTS}}), Timeline));
	EXPECT_TRUE(Timeline.m_vEvents.empty());
}

TEST(RankViewTimeline, RejectsInvalidSwitchNumber)
{
	SViewTimeline Timeline;
	EXPECT_FALSE(ReadData(TimelineData({}, {{1, 256, 0, 0, 0, 0, 0, 0, 0, 0, 0}}), Timeline));
}

TEST(RankViewTimeline, RejectsUnknownMessageType)
{
	SViewTimeline Timeline;
	EXPECT_FALSE(ReadData(TimelineData({}, {}, {{1, 99, 0, 0, 0, 0, 0}}), Timeline));
}

TEST(RankViewTimeline, OversizeOutputIsRejectedBeforeWritingAnyBytes)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	SViewTimeline Timeline;
	Timeline.m_vMessages.resize(MAX_TIMELINE_BYTES / sizeof(SViewMessage) + 1);
	IOHANDLE File = pStorage->OpenFile("oversize.events", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	EXPECT_FALSE(WriteViewTimeline(File, Timeline));
	EXPECT_EQ(io_tell(File), 0);
	EXPECT_EQ(io_close(File), 0);
}

TEST(RankViewTimeline, RejectsRaceFinishClientOutsideClientArray)
{
	SViewTimeline Timeline;
	EXPECT_FALSE(ReadData(TimelineData({}, {}, {{1, 0, MAX_CLIENTS, 0, 0, 0, 0}}), Timeline));
}

TEST(RankViewTimeline, RejectsUnorderedTicks)
{
	SViewTimeline Timeline;
	EXPECT_FALSE(ReadData(TimelineData({{2, NETEVENTTYPE_SPAWN, 0, 0, 0}, {1, NETEVENTTYPE_SPAWN, 0, 0, 0}}), Timeline));
}

TEST(RankViewTimeline, RejectsTruncatedRecord)
{
	SViewTimeline Timeline;
	std::string Data = TimelineData({{1, NETEVENTTYPE_SPAWN, 0, 0, 0}});
	Data.pop_back();
	EXPECT_FALSE(ReadData(Data, Timeline));
}

TEST(RankViewTimeline, RejectsTrailingData)
{
	SViewTimeline Timeline;
	EXPECT_FALSE(ReadData(TimelineData() + "x", Timeline));
}

TEST(RankViewTimeline, RejectsEmptyShortAndUnknownVersionData)
{
	SViewTimeline Timeline;
	EXPECT_FALSE(ReadData("", Timeline));
	const std::string Valid = TimelineData({{1, NETEVENTTYPE_SPAWN, 0, 0, 0}});
	EXPECT_FALSE(ReadData(Valid.substr(0, 7), Timeline));
	EXPECT_FALSE(ReadData(TimelineData({{1, NETEVENTTYPE_SPAWN, 0, 0, 0}}, {}, {}, "QMGHEVT1"), Timeline));
	EXPECT_FALSE(ReadData(std::string("\0\0\0\0\0\0\0\0", 8), Timeline));
}

TEST(RankViewTimeline, RejectsEveryTruncatedPrefixAndClearsOutput)
{
	const std::string Valid = TimelineData(
		{{0, NETEVENTTYPE_SPAWN, 1, 2, 3}},
		{{2, 7, 3, 1, 0, 0, 0, 0, 0, 0, 0}},
		{{3, 1, 5, 0, 0, 0, 0}});
	SViewTimeline Complete;
	ASSERT_TRUE(ReadData(Valid, Complete));
	for(size_t End = 0; End < Valid.size(); ++End)
	{
		SCOPED_TRACE(End);
		SViewTimeline Truncated;
		SViewEvent StaleEvent = {};
		Truncated.m_vEvents.push_back(StaleEvent);
		EXPECT_FALSE(ReadData(Valid.substr(0, End), Truncated));
		EXPECT_TRUE(Truncated.m_vEvents.empty());
		EXPECT_TRUE(Truncated.m_vSwitchStates.empty());
		EXPECT_TRUE(Truncated.m_vMessages.empty());
	}
}

TEST(RankViewTimeline, AcceptsBoundaryEventSwitchAndMessageValues)
{
	SViewTimeline Timeline;
	const std::string Data = TimelineData(
		{
			{0, NETEVENTTYPE_DEATH, 0, 0, 0},
			{0, NETEVENTTYPE_DEATH, 0, 0, MAX_CLIENTS - 1},
			{0, NETEVENTTYPE_SPAWN, -1, -2, -3},
		},
		{
			{0, 255, NUM_DDRACE_TEAMS - 1, 0, 0, 0, 0, 0, 0, 0, 0},
			{0, 0, -1, 0, 0, 0, 0, 0, 0, 0, 0},
		},
		{
			{0, 0, 0, 0, 0, 0, 0},
			{0, 0, MAX_CLIENTS - 1, 0, 0, 0, 0},
			{0, 1, -1000, 0, 0, 0, 0},
			{0, 2, 0, 0, 0, 0, 0},
			{0, 3, 0, 0, 0, 0, 0},
		});
	ASSERT_TRUE(ReadData(Data, Timeline));
	ASSERT_EQ(Timeline.m_vEvents.size(), 3U);
	EXPECT_EQ(Timeline.m_vEvents[1].m_aData[2], MAX_CLIENTS - 1);
	ASSERT_EQ(Timeline.m_vSwitchStates.size(), 2U);
	EXPECT_EQ(Timeline.m_vSwitchStates[0].m_Team, NUM_DDRACE_TEAMS - 1);
	EXPECT_EQ(Timeline.m_vSwitchStates[1].m_Team, -1);
	ASSERT_EQ(Timeline.m_vMessages.size(), 5U);
	EXPECT_EQ(Timeline.m_vMessages[1].m_aData[0], MAX_CLIENTS - 1);
	EXPECT_EQ(Timeline.m_vMessages[2].m_aData[0], -1000);
}

TEST(RankViewTimeline, RejectsNegativeOrUnorderedTicksInEverySection)
{
	SViewTimeline Timeline;
	EXPECT_FALSE(ReadData(TimelineData({{-1, NETEVENTTYPE_SPAWN, 0, 0, 0}}), Timeline));
	EXPECT_FALSE(ReadData(TimelineData({}, {{2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}}), Timeline));
	EXPECT_FALSE(ReadData(TimelineData({}, {}, {{2, 1, 0, 0, 0, 0, 0}, {1, 1, 0, 0, 0, 0, 0}}), Timeline));
	EXPECT_FALSE(ReadData(TimelineData({}, {}, {{-1, 1, 0, 0, 0, 0, 0}}), Timeline));
	// 各段 tick 只要求段内非递减，不同段之间互不比较。
	EXPECT_TRUE(ReadData(TimelineData({{10, NETEVENTTYPE_SPAWN, 0, 0, 0}}, {{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}}, {{0, 1, 0, 0, 0, 0, 0}}), Timeline));
}

TEST(RankViewTimeline, WriteAndReadRoundTripsAllSections)
{
	SViewTimeline Source;
	SViewEvent Event = {};
	Event.m_RelTick = 12;
	Event.m_Type = NETEVENTTYPE_DEATH;
	Event.m_aData[0] = 100;
	Event.m_aData[1] = 200;
	Event.m_aData[2] = MAX_CLIENTS - 1;
	Source.m_vEvents.push_back(Event);

	SViewSwitchState Switch = {};
	Switch.m_RelTick = 20;
	Switch.m_HighestSwitchNumber = 2;
	Switch.m_Team = 7;
	Switch.m_aStatus[0] = 0x5;
	Source.m_vSwitchStates.push_back(Switch);

	SViewMessage Message = {};
	Message.m_RelTick = 30;
	Message.m_Type = EViewMessageType::RACE_TIME;
	Message.m_aData[0] = 1234;
	Source.m_vMessages.push_back(Message);

	SViewTimeline Read;
	ASSERT_TRUE(WriteThenRead(Source, Read));
	ASSERT_EQ(Read.m_vEvents.size(), 1u);
	EXPECT_EQ(Read.m_vEvents[0].m_RelTick, 12);
	EXPECT_EQ(Read.m_vEvents[0].m_Type, NETEVENTTYPE_DEATH);
	EXPECT_EQ(Read.m_vEvents[0].m_aData[2], MAX_CLIENTS - 1);
	ASSERT_EQ(Read.m_vSwitchStates.size(), 1u);
	EXPECT_EQ(Read.m_vSwitchStates[0].m_RelTick, 20);
	EXPECT_EQ(Read.m_vSwitchStates[0].m_Team, 7);
	EXPECT_EQ(Read.m_vSwitchStates[0].m_aStatus[0], 0x5u);
	ASSERT_EQ(Read.m_vMessages.size(), 1u);
	EXPECT_EQ(Read.m_vMessages[0].m_Type, EViewMessageType::RACE_TIME);
	EXPECT_EQ(Read.m_vMessages[0].m_aData[0], 1234);
}

TEST(RankViewTimeline, PracticeStyleTimelineWithEmptyMessageSectionRoundTrips)
{
	// 练习 /pg 写出的文件没有消息段；读取器必须接受 0 条并保留事件。
	SViewTimeline Source;
	SViewEvent Event = {};
	Event.m_RelTick = 0;
	Event.m_Type = NETEVENTTYPE_EXPLOSION;
	Source.m_vEvents.push_back(Event);

	SViewTimeline Read;
	ASSERT_TRUE(WriteThenRead(Source, Read));
	ASSERT_EQ(Read.m_vEvents.size(), 1u);
	EXPECT_EQ(Read.m_vEvents[0].m_Type, NETEVENTTYPE_EXPLOSION);
	EXPECT_TRUE(Read.m_vSwitchStates.empty());
	EXPECT_TRUE(Read.m_vMessages.empty());
}

TEST(RankViewTimeline, MovingWaterFollowsSourceRoundAcrossSeeksWithoutChangingCache)
{
	CViewRoundStarts Starts;
	EXPECT_EQ(Starts.At(101, 90), 90);
	Starts.Record(100, 80);
	const auto InitialBytes = Starts.Bytes();
	Starts.Record(110, 80);
	EXPECT_EQ(Starts.Bytes(), InitialBytes);
	Starts.Record(120, 120);
	EXPECT_EQ(Starts.At(120, 0), 120);
	EXPECT_EQ(Starts.At(180, 0), 120);
	EXPECT_EQ(Starts.At(119, 0), 80);
	EXPECT_EQ(Starts.At(99, 50), 50);
}

TEST(RankViewTimeline, CachedReplayProbesItsOwnStartWithoutChangingSourceBounds)
{
	IDemoPlayer::CInfo Info{};
	Info.m_FirstTick = 100;
	Info.m_LastTick = 900;
	Info.m_NumTimelineMarkers = 2;
	Info.m_aTimelineMarkers[0] = 250;
	Info.m_aTimelineMarkers[1] = 750;
	SReplayMetadata Official(Info, false);
	EXPECT_EQ(Official.FirstTick(), 250);
	EXPECT_EQ(Official.RoundProbeTick(), 251);
	EXPECT_EQ(Official.m_Source.m_FirstTick, 100);
	EXPECT_EQ(Official.m_Source.m_LastTick, 900);
	Official.RecordRoundStart(245, 115, true);
	Official.RecordRoundStart(251, 251, true);
	EXPECT_EQ(Official.m_RoundStarts.At(260, 0), 115);

	SReplayMetadata Imported(Info, true);
	EXPECT_EQ(Imported.FirstTick(), 100);
	EXPECT_EQ(Imported.RoundProbeTick(), 101);
	EXPECT_EQ(Imported.m_RoundStarts.At(260, 0), 0);
	Imported.RecordRoundStart(100, 85, false);
	Imported.RecordRoundStart(251, 251, false);
	EXPECT_EQ(Imported.m_RoundStarts.At(260, 0), 251);
	EXPECT_EQ(Imported.m_RoundStarts.At(250, 0), 85);
}

TEST(RankViewTimeline, CachedReplaySkipsUnseekableStartAndUsesWholeDemoWithoutMarkers)
{
	IDemoPlayer::CInfo Info{};
	Info.m_FirstTick = 42;
	Info.m_LastTick = 120;
	EXPECT_EQ(SReplayMetadata(Info, false).RoundProbeTick(), 43);
	Info.m_NumTimelineMarkers = 2;
	Info.m_aTimelineMarkers[0] = -1;
	EXPECT_FALSE(SReplayMetadata(Info, false).RoundProbeTick());
	Info.m_aTimelineMarkers[0] = Info.m_LastTick;
	EXPECT_FALSE(SReplayMetadata(Info, false).RoundProbeTick());
}

TEST(RankViewTimeline, MovingWaterReadsRoundStartsFromBothDemoProtocols)
{
	CSnapshotBuilder Builder;
	CSnapshotBuffer Buffer;
	CNetObj_GameInfo Info{};
	Info.m_RoundStartTick = 135;
	Builder.Init();
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_GAMEINFO, 0, &Info, sizeof(Info)));
	ASSERT_GT(Builder.Finish(&Buffer), 0);
	EXPECT_EQ(QmReplayRoundStart(*Buffer.AsSnapshot(), false), 135);

	protocol7::CNetObj_GameData Data{};
	Data.m_GameStartTick = 420;
	Builder.Init();
	ASSERT_TRUE(Builder.NewItem(protocol7::NETOBJTYPE_GAMEDATA, 0, &Data, sizeof(Data)));
	ASSERT_GT(Builder.Finish(&Buffer), 0);
	EXPECT_EQ(QmReplayRoundStart(*Buffer.AsSnapshot(), true), 420);

	Builder.Init();
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_GAMEINFO, 0, &Info, sizeof(int)));
	ASSERT_GT(Builder.Finish(&Buffer), 0);
	EXPECT_FALSE(QmReplayRoundStart(*Buffer.AsSnapshot(), false));
	EXPECT_FALSE(QmReplayRoundStart(*CSnapshot::EmptySnapshot(), true));
}

TEST(RankReplayTracks, DeepFrozenTeammateKeepsThePathFromBeforeDeepFreeze)
{
	const std::string Manifest = R"({"status":"ok","map":"Map","kind":"solo","rank":1,"ts":1700,"demo":"a.demo.gz","team":8,"cid":2,"ghosts":[2]})";
	std::vector<qmclient::rank_demo::SEntry> vEntries;
	ASSERT_TRUE(qmclient::rank_demo::ParseManifest(reinterpret_cast<const unsigned char *>(Manifest.data()), Manifest.size(), vEntries));
	ASSERT_EQ(vEntries.size(), 1U);
	CReplayRoster Roster;
	Roster.Init(vEntries.front());
	STrackContext Track;
	Track.m_Cid = 9;
	ASSERT_FALSE(Roster.IsListed(Track.m_Cid));
	ASSERT_TRUE(Roster.CanRecord(Track.m_Cid, 8, 8));
	CNetObj_DDNetCharacter Character{};
	CGhostCharacter Frame{};
	for(int Tick = 100; Tick < 130; ++Tick)
	{
		Frame.m_Tick = Tick;
		ASSERT_TRUE(Track.AddFrame(Frame, &Character));
	}
	EXPECT_FALSE(Roster.IsPlayable(Track));

	Character.m_FreezeEnd = -1;
	Frame.m_Tick = 130;
	ASSERT_TRUE(Track.AddFrame(Frame, &Character));
	Character.m_FreezeEnd = 0;
	Frame.m_Tick = 131;
	ASSERT_TRUE(Track.AddFrame(Frame, &Character));

	ASSERT_TRUE(Roster.IsPlayable(Track));
	EXPECT_EQ(Track.m_Path.Size(), 32);
	EXPECT_EQ(Track.m_Path.Get(0)->m_Tick, 100);
	EXPECT_EQ(Track.m_Path.Get(31)->m_Tick, 131);
	EXPECT_FALSE(Roster.CanRecord(Track.m_Cid, 8, 9));
	// 结算时仍属于主选手队伍才保留深冻分身；离队后的队伍号不能混入回放。
	EXPECT_TRUE(Roster.IsPlayableForTeam(Track, 8, 8));
	EXPECT_FALSE(Roster.IsPlayableForTeam(Track, 0, 8));
	// 跑图期间记录过队伍号时，结算时已离队（live team=0）也不能丢掉深冻分身。
	Track.m_Team = 8;
	EXPECT_EQ(Track.TeamOr(0), 8);
	EXPECT_TRUE(Roster.IsPlayableForTeam(Track, Track.TeamOr(0), 8));
	EXPECT_EQ(Track.TeamOr(-1), 8);
	STrackContext NoTeam;
	EXPECT_EQ(NoTeam.TeamOr(0), 0);
}

TEST(RankReplayTracks, UnlistedPlayersRequireAnExplicitSharedTeamAndDeepFreeze)
{
	qmclient::rank_demo::SEntry Entry;
	Entry.m_HasGhosts = true;
	Entry.m_vGhosts = {0};
	CReplayRoster Roster;
	Roster.Init(Entry);
	STrackContext Track;
	Track.m_Cid = 1;
	EXPECT_FALSE(Roster.CanRecord(1, -1, -1));
	EXPECT_FALSE(Roster.CanRecord(1, TEAM_FLOCK, TEAM_FLOCK));
	EXPECT_FALSE(Roster.CanRecord(1, TEAM_SUPER, TEAM_SUPER));
	EXPECT_FALSE(Roster.CanRecord(1, 8, 7));
	ASSERT_TRUE(Roster.CanRecord(1, 8, 8));

	CNetObj_DDNetCharacter Character{};
	Character.m_FreezeEnd = 140;
	CGhostCharacter Frame{};
	for(int Tick = 100; Tick < 130; ++Tick)
	{
		Frame.m_Tick = Tick;
		ASSERT_TRUE(Track.AddFrame(Frame, Tick < 115 ? &Character : nullptr));
	}
	EXPECT_FALSE(Roster.IsPlayable(Track));
}

TEST(RankReplayTracks, ListedPlayersNeedNeitherTeamMessagesNorFreezing)
{
	qmclient::rank_demo::SEntry Entry;
	Entry.m_HasGhosts = true;
	Entry.m_vGhosts = {0, 4};
	CReplayRoster Roster;
	Roster.Init(Entry);
	STrackContext Track;
	Track.m_Cid = 4;
	ASSERT_TRUE(Roster.CanRecord(4, -1, -1));
	CGhostCharacter Frame{};
	for(int Tick = 0; Tick < 25; ++Tick)
	{
		Frame.m_Tick = Tick;
		ASSERT_TRUE(Track.AddFrame(Frame, nullptr));
	}
	EXPECT_TRUE(Roster.IsPlayable(Track));
	Roster.Init({});
	EXPECT_TRUE(Roster.CanRecord(9, -1, -1));
}

TEST(RankReplayTracks, FallingBackToTheRosterFreesOnlySupplementalSamples)
{
	qmclient::rank_demo::SEntry Entry;
	Entry.m_HasGhosts = true;
	Entry.m_vGhosts = {2};
	CReplayRoster Roster;
	Roster.Init(Entry);
	std::map<int, STrackContext> Tracks;
	CGhostCharacter Frame{};
	CNetObj_DDNetCharacter Character{};
	Character.m_FreezeEnd = -1;
	Tracks[2].m_Cid = 2;
	Tracks[9].m_Cid = 9;
	for(int Tick = 0; Tick < 25; ++Tick)
	{
		Frame.m_Tick = Tick;
		ASSERT_TRUE(Tracks[2].AddFrame(Frame, nullptr));
		ASSERT_TRUE(Tracks[9].AddFrame(Frame, &Character));
	}
	ASSERT_TRUE(Roster.IsPlayable(Tracks[9]));
	EXPECT_EQ(Roster.KeepListedOnly(Tracks), 25U);
	EXPECT_TRUE(Roster.IsPlayable(Tracks[2]));
	EXPECT_EQ(Tracks[9].m_Path.Size(), 0);
	EXPECT_FALSE(Roster.CanRecord(9, 8, 8));
}
