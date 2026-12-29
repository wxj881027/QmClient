#include <base/bytes.h>

#include <generated/protocol.h>

#include <gtest/gtest.h>
#include <test/support/demo_storage_state.h>

#include <chrono>
#include <cstdlib>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{
	class CSeekReadOperations : public CDemoPlayer::CMapDataOperations
	{
	public:
		bool m_EofOnNextRead = false;
		bool m_ReportError = false;

		unsigned ReadChunkHeaderBytes(IOHANDLE File, void *pData, unsigned Size) noexcept override
		{
			if(m_EofOnNextRead)
			{
				m_EofOnNextRead = false;
				return 0;
			}
			return CMapDataOperations::ReadChunkHeaderBytes(File, pData, Size);
		}
		int Error(IOHANDLE File) noexcept override { return m_ReportError ? 1 : CMapDataOperations::Error(File); }
	};

	class DemoSeekIntegration : public ::testing::Test
	{
	protected:
		CDemoStorageState m_State;
		CSeekReadOperations m_ReadOperations;
		CDemoPlayer m_Player{&*m_State.m_pDelta, &*m_State.m_pDeltaSixup, false, &m_ReadOperations, CDemoPlayer::ETimeMode::UNCACHED};
		void SetUp() override
		{
			ASSERT_NE(m_State.m_pStorage, nullptr);
			CNetBase::Init();
		}
		void TearDown() override { m_Player.Stop(); }
		void Load(std::initializer_list<int> Ticks)
		{
			ASSERT_NO_FATAL_FAILURE(m_State.CreateTimeline(Ticks));
			ASSERT_EQ(m_Player.Load(m_State.m_pStorage.get(), "source.demo", IStorage::TYPE_SAVE, false), 0);
		}
	};
}

TEST_F(DemoSeekIntegration, SeekingNearTheBeginningOfATwoTickDemoUsesAValidKeyframe)
{
	ASSERT_NO_FATAL_FAILURE(Load({0, 1}));
	ASSERT_TRUE(m_Player.SetPos(1));
	EXPECT_TRUE(m_Player.IsPlaying());
	EXPECT_EQ(m_Player.Info()->m_Info.m_CurrentTick, 1);
}

TEST_F(DemoSeekIntegration, AZeroSpanWithRepeatedTicksDoesNotProduceANonFiniteIndex)
{
	ASSERT_NO_FATAL_FAILURE(Load({100, 100}));
	ASSERT_TRUE(m_Player.SetPos(100));
	EXPECT_TRUE(m_Player.IsPlaying());
	EXPECT_EQ(m_Player.Info()->m_Info.m_CurrentTick, 100);
}

TEST_F(DemoSeekIntegration, RepeatedTicksPublishZeroInterpolation)
{
	ASSERT_NO_FATAL_FAILURE(Load({100, 100}));
	ASSERT_TRUE(m_Player.Play());
	m_Player.Update(false);
	EXPECT_FLOAT_EQ(m_Player.Info()->m_IntraTick, 0.0f);
	EXPECT_FLOAT_EQ(m_Player.Info()->m_IntraTickSincePrev, 0.0f);
	EXPECT_FLOAT_EQ(m_Player.Info()->m_TickTime, 0.0f);
}

TEST_F(DemoSeekIntegration, RewindingStartsTheListenerWithSnapshotDataFromTheNewPosition)
{
	ASSERT_NO_FATAL_FAILURE(Load({100, 200, 300, 400, 500}));
	ASSERT_TRUE(m_Player.Play());
	ASSERT_TRUE(m_Player.SetPos(401));
	struct CListener : CDemoPlayer::IListener
	{
		const CDemoPlayer &m_Player;
		std::vector<int> m_vTicks;
		explicit CListener(const CDemoPlayer &Player) : m_Player(Player) {}
		void OnDemoPlayerSnapshot(void *, int) override { m_vTicks.push_back(m_Player.Info()->m_Info.m_CurrentTick); }
		void OnDemoPlayerMessage(void *, int) override {}
	} Listener(m_Player);
	m_Player.SetListener(&Listener);
	EXPECT_TRUE(m_Player.SetPos(101));
	m_Player.SetListener(nullptr);
	ASSERT_FALSE(Listener.m_vTicks.empty());
	EXPECT_EQ(Listener.m_vTicks.front(), 100);
}

TEST_F(DemoSeekIntegration, SeekingBeforeTheFirstTickKeepsTheExistingClamp)
{
	ASSERT_NO_FATAL_FAILURE(Load({100, 101}));
	ASSERT_TRUE(m_Player.SetPos(std::numeric_limits<int>::min()));
	EXPECT_TRUE(m_Player.IsPlaying());
	EXPECT_EQ(m_Player.Info()->m_Info.m_FirstTick, 100);
	EXPECT_EQ(m_Player.Info()->m_Info.m_LastTick, 101);
}

TEST_F(DemoSeekIntegration, InvalidSpeedKeepsTheLastPlayableSpeed)
{
	ASSERT_NO_FATAL_FAILURE(Load({100, 101, 102}));
	m_Player.SetSpeed(2.0f);
	m_Player.SetSpeed(std::numeric_limits<float>::quiet_NaN());
	EXPECT_FLOAT_EQ(m_Player.BaseInfo()->m_Speed, 2.0f);
	m_Player.SetSpeed(1.0f);
	EXPECT_FLOAT_EQ(m_Player.BaseInfo()->m_Speed, 1.0f);
}

TEST_F(DemoSeekIntegration, OrdinarySeekingStillPlaysTheWantedTick)
{
	ASSERT_NO_FATAL_FAILURE(Load({100, 150, 200, 250, 300}));
	ASSERT_TRUE(m_Player.SetPos(201));
	EXPECT_TRUE(m_Player.IsPlaying());
	EXPECT_EQ(m_Player.Info()->m_Info.m_CurrentTick, 200);
}

TEST_F(DemoSeekIntegration, RepeatedBackwardSeekingKeepsTheFileUsable)
{
	ASSERT_NO_FATAL_FAILURE(Load({100, 101}));
	ASSERT_TRUE(m_Player.SetPos(101));
	ASSERT_TRUE(m_Player.SetPos(100));
	EXPECT_TRUE(m_Player.IsPlaying());
	EXPECT_EQ(m_Player.ErrorMessage()[0], '\0');
}

TEST_F(DemoSeekIntegration, SeekingNearTheMaximumTickKeepsAValidKeyframe)
{
	ASSERT_NO_FATAL_FAILURE(Load({MAX_TICK - 2, MAX_TICK - 1}));
	ASSERT_TRUE(m_Player.SetPos(MAX_TICK - 1));
	EXPECT_TRUE(m_Player.IsPlaying());
	EXPECT_EQ(m_Player.Info()->m_Info.m_CurrentTick, MAX_TICK - 1);
}

TEST_F(DemoSeekIntegration, SeekingWhileManuallyPausedDoesNotResumePlayback)
{
	ASSERT_NO_FATAL_FAILURE(Load({100, 200, 300, 400}));
	ASSERT_TRUE(m_Player.Play());
	m_Player.Pause();
	ASSERT_TRUE(m_Player.SetPos(301));
	EXPECT_TRUE(m_Player.Info()->m_Info.m_Paused);
	const int PausedTick = m_Player.Info()->m_Info.m_CurrentTick;
	m_Player.Update(false);
	EXPECT_EQ(m_Player.Info()->m_Info.m_CurrentTick, PausedTick);
	m_Player.Unpause();
	m_Player.Update(false);
	EXPECT_EQ(m_Player.Info()->m_Info.m_CurrentTick, 400);
}

TEST_F(DemoSeekIntegration, EarlyEndWhileSeekingReturnsFailureAndAllowsRetry)
{
	ASSERT_NO_FATAL_FAILURE(m_State.CreateTimeline({100, 200, 300, 400, 500}));
	for(const int Target : {301, 302})
	{
		SCOPED_TRACE(Target);
		ASSERT_EQ(m_Player.Load(m_State.m_pStorage.get(), "source.demo", IStorage::TYPE_SAVE, false), 0);
		ASSERT_TRUE(m_Player.Play());
		m_ReadOperations.m_EofOnNextRead = true;
		EXPECT_FALSE(m_Player.SetPos(Target));
		ASSERT_TRUE(m_Player.IsPlaying());
		EXPECT_TRUE(m_Player.BaseInfo()->m_Paused);
		EXPECT_TRUE(m_Player.SetPos(Target));
		m_Player.Stop();
	}
}

TEST_F(DemoSeekIntegration, ReadErrorAfterIndexedKeyframesRejectsLoadAndAllowsRetry)
{
	ASSERT_NO_FATAL_FAILURE(m_State.CreateTimeline({100, 200, 300}));
	m_ReadOperations.m_ReportError = true;
	EXPECT_NE(m_Player.Load(m_State.m_pStorage.get(), "source.demo", IStorage::TYPE_SAVE, false), 0);
	ASSERT_FALSE(m_Player.IsPlaying());
	m_ReadOperations.m_ReportError = false;
	EXPECT_EQ(m_Player.Load(m_State.m_pStorage.get(), "source.demo", IStorage::TYPE_SAVE, false), 0);
}

TEST_F(DemoSeekIntegration, SeekingAfterEndKeepsThePauseUntilExplicitlyResumed)
{
	ASSERT_NO_FATAL_FAILURE(Load({100, 200, 300, 400}));
	ASSERT_TRUE(m_Player.Play());
	m_Player.Update(false);
	ASSERT_TRUE(m_Player.Info()->m_Info.m_Paused);
	ASSERT_TRUE(m_Player.SetPos(201));
	EXPECT_TRUE(m_Player.Info()->m_Info.m_Paused);
	EXPECT_EQ(m_Player.Info()->m_Info.m_CurrentTick, 200);
	m_Player.Unpause();
	m_Player.Update(false);
	EXPECT_EQ(m_Player.Info()->m_Info.m_CurrentTick, 400);
}

namespace
{
	class DemoBufferedPlayback : public ::testing::Test
	{
	protected:
		CDemoStorageState m_State;
		CDemoPlayer m_Player{m_State.m_pDelta.get(), m_State.m_pDeltaSixup.get(), false, nullptr, CDemoPlayer::ETimeMode::UNCACHED};

		void SetUp() override
		{
			ASSERT_NE(m_State.m_pStorage, nullptr);
			CNetBase::Init();
		}
		void TearDown() override { m_Player.Stop(); }

		void Append(const unsigned char *pBytes, unsigned Size)
		{
			IOHANDLE File = m_State.m_pStorage->OpenFile("source.demo", IOFLAG_APPEND, IStorage::TYPE_SAVE);
			ASSERT_NE(File, nullptr);
			EXPECT_EQ(io_write(File, pBytes, Size), Size);
			EXPECT_EQ(io_close(File), 0);
		}
	};
}

TEST_F(DemoBufferedPlayback, FullAndDeltaSnapshotsAndMessagesSurviveWindowBoundariesAndRewind)
{
	struct CListener : CDemoPlayer::IListener
	{
		std::vector<int> m_vValues;
		std::vector<std::string> m_vMessages;
		void OnDemoPlayerSnapshot(void *pData, int) override
		{
			const auto *pFlag = static_cast<const CNetObj_Flag *>(static_cast<const CSnapshot *>(pData)->FindItem(NETOBJTYPE_FLAG, 0));
			ASSERT_NE(pFlag, nullptr);
			m_vValues.push_back(pFlag->m_X);
		}
		void OnDemoPlayerMessage(void *pData, int Size) override { m_vMessages.emplace_back(static_cast<const char *>(pData), Size); }
	} Listener;

	unsigned char aMap[] = {1, 2, 3, 4};
	auto &Recorder = m_State.m_Recorder;
	ASSERT_EQ(Recorder.Start(m_State.m_pStorage.get(), "source.demo", "test", "map", SHA256_DIGEST{}, 0, "client", sizeof(aMap), aMap, nullptr, nullptr, nullptr), 0);
	std::vector<int> vValues;
	std::vector<std::string> vMessages;
	CSnapshotBuilder Builder;
	CSnapshotBuffer Buffer;
	for(int Tick = 100; Tick <= 420; ++Tick)
	{
		Builder.Init(false);
		CNetObj_Flag Flag{};
		Flag.m_X = (Tick - 100) / 3;
		vValues.push_back(Flag.m_X);
		ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_FLAG, 0, &Flag, sizeof(Flag)));
		const int Size = Builder.Finish(&Buffer);
		ASSERT_GT(Size, 0);
		Recorder.RecordSnapshot(Tick, Buffer.AsSnapshot(), Size);
		std::string Message(1027, static_cast<char>('A' + Tick % 17));
		Recorder.RecordMessage(Message.data(), static_cast<int>(Message.size()));
		Message.push_back('\0');
		vMessages.push_back(std::move(Message));
	}
	ASSERT_EQ(Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), 0);
	ASSERT_GT(m_State.Read("source.demo").size(), 2U * CSnapshot::MAX_SIZE);
	m_Player.SetListener(&Listener);
	ASSERT_EQ(m_Player.Load(m_State.m_pStorage.get(), "source.demo", IStorage::TYPE_SAVE, false), 0);
	ASSERT_TRUE(m_Player.Play());
	std::unique_ptr<unsigned char, decltype(&std::free)> pMap(m_Player.GetMapData(m_State.m_pStorage.get()), &std::free);
	ASSERT_NE(pMap, nullptr);
	EXPECT_EQ(mem_comp(pMap.get(), aMap, sizeof(aMap)), 0);
	m_Player.Update(false);
	EXPECT_TRUE(m_Player.BaseInfo()->m_Paused);
	EXPECT_EQ(Listener.m_vValues, vValues);
	EXPECT_EQ(Listener.m_vMessages, vMessages);

	Listener.m_vValues.clear();
	ASSERT_TRUE(m_Player.SetPos(137));
	EXPECT_TRUE(m_Player.BaseInfo()->m_Paused);
	EXPECT_EQ(m_Player.BaseInfo()->m_CurrentTick, 136);
	ASSERT_FALSE(Listener.m_vValues.empty());
	EXPECT_EQ(Listener.m_vValues.back(), vValues[36]);
	m_Player.SetListener(nullptr);
}

TEST_F(DemoBufferedPlayback, PausedLiveScanResumesAtPartialHeaderWithoutLosingPrefetchedTicks)
{
	ASSERT_NO_FATAL_FAILURE(m_State.CreateTimeline({100, 110, 120, 130}));
	// 只写非关键帧的绝对 tick 标记，等首次索引扫描完再补齐它和下一个压缩 tick。
	unsigned char aAppend[] = {0x80, 0, 0, 0, 0, 0xa3};
	uint_to_bytes_be(aAppend + 1, 250);
	ASSERT_NO_FATAL_FAILURE(Append(aAppend, 3));
	ASSERT_EQ(m_Player.Load(m_State.m_pStorage.get(), "source.demo", IStorage::TYPE_SAVE, false), 0);
	ASSERT_TRUE(m_Player.Play());
	m_Player.Pause();
	const int PausedTick = m_Player.BaseInfo()->m_CurrentTick;
	ASSERT_EQ(m_Player.BaseInfo()->m_LastTick, 130);
	ASSERT_NO_FATAL_FAILURE(Append(aAppend + 3, sizeof(aAppend) - 3));

	const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
	while(m_Player.IsPlaying() && m_Player.BaseInfo()->m_LastTick == 130 && std::chrono::steady_clock::now() < Deadline)
	{
		m_Player.Update(false);
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	ASSERT_TRUE(m_Player.IsPlaying());
	EXPECT_TRUE(m_Player.BaseInfo()->m_LiveDemo);
	EXPECT_EQ(m_Player.BaseInfo()->m_LastTick, 253);
	EXPECT_EQ(m_Player.BaseInfo()->m_CurrentTick, PausedTick);
	EXPECT_TRUE(m_Player.BaseInfo()->m_Paused);
	m_Player.Unpause();
	m_Player.Update(false);
	EXPECT_TRUE(m_Player.IsPlaying());
	EXPECT_EQ(m_Player.BaseInfo()->m_CurrentTick, 253);
	EXPECT_EQ(m_Player.ErrorMessage()[0], '\0');
}

TEST_F(DemoBufferedPlayback, StopFromListenerDiscardsUnreadBlocksAndReloadStartsAtItsOwnFirstTick)
{
	struct CListener : CDemoPlayer::IListener
	{
		CDemoPlayer &m_Player;
		int m_Snapshots = 0;
		explicit CListener(CDemoPlayer &Player) : m_Player(Player) {}
		void OnDemoPlayerSnapshot(void *, int) override
		{
			++m_Snapshots;
			m_Player.Stop("listener stopped");
		}
		void OnDemoPlayerMessage(void *, int) override { ADD_FAILURE(); }
	} Listener(m_Player);
	ASSERT_NO_FATAL_FAILURE(m_State.Create());
	m_Player.SetListener(&Listener);
	ASSERT_EQ(m_Player.Load(m_State.m_pStorage.get(), "source.demo", IStorage::TYPE_SAVE, false), 0);
	EXPECT_FALSE(m_Player.Play());
	EXPECT_EQ(Listener.m_Snapshots, 1);
	EXPECT_FALSE(m_Player.IsPlaying());
	m_Player.Update(false);
	EXPECT_STREQ(m_Player.ErrorMessage(), "listener stopped");
	m_Player.SetListener(nullptr);
	ASSERT_NO_FATAL_FAILURE(m_State.CreateTimeline({400, 410, 420}));
	ASSERT_EQ(m_Player.Load(m_State.m_pStorage.get(), "source.demo", IStorage::TYPE_SAVE, false), 0);
	ASSERT_TRUE(m_Player.Play());
	EXPECT_EQ(m_Player.BaseInfo()->m_CurrentTick, 410);
	EXPECT_EQ(m_Player.BaseInfo()->m_LastTick, 420);
}

TEST_F(DemoBufferedPlayback, SparseKeyframesStartAtThePrecedingTickIncludingAnExactPrerollMatch)
{
	ASSERT_NO_FATAL_FAILURE(m_State.CreateTimeline({100, 101, 102, 103, 300, 400, 600000, 600005, 600010, 900000}));
	ASSERT_EQ(m_Player.Load(m_State.m_pStorage.get(), "source.demo", IStorage::TYPE_SAVE, false), 0);
	struct CListener : CDemoPlayer::IListener
	{
		const CDemoPlayer &m_Player;
		std::vector<int> m_vTicks;
		explicit CListener(const CDemoPlayer &Player) : m_Player(Player) {}
		void OnDemoPlayerSnapshot(void *, int) override { m_vTicks.push_back(m_Player.BaseInfo()->m_CurrentTick); }
		void OnDemoPlayerMessage(void *, int) override {}
	} Listener(m_Player);
	m_Player.SetListener(&Listener);
	ASSERT_TRUE(m_Player.SetPos(600005));
	ASSERT_FALSE(Listener.m_vTicks.empty());
	EXPECT_EQ(Listener.m_vTicks.front(), 600000);
	Listener.m_vTicks.clear();
	ASSERT_TRUE(m_Player.SetPos(350));
	ASSERT_FALSE(Listener.m_vTicks.empty());
	EXPECT_EQ(Listener.m_vTicks.front(), 300);
	m_Player.SetListener(nullptr);
}

TEST_F(DemoBufferedPlayback, VersionFourStillDecodesAllSixLegacyTickDeltaBits)
{
	ASSERT_NO_FATAL_FAILURE(m_State.CreateTimeline({100, 110, 120}));
	auto Bytes = m_State.Read("source.demo");
	const size_t Extension = sizeof(CDemoHeader) + sizeof(CTimelineMarkers);
	ASSERT_GT(Bytes.size(), Extension + sizeof(CUuid) + sizeof(SHA256_DIGEST));
	Bytes[offsetof(CDemoHeader, m_Version)] = 4;
	Bytes.erase(Extension, sizeof(CUuid) + sizeof(SHA256_DIGEST));
	// 旧版本 0xa1 的低六位代表 33，新版本才把第 5 位当作压缩标志。
	Bytes.push_back(static_cast<char>(0xa1));
	ASSERT_NO_FATAL_FAILURE(m_State.Write("legacy.demo", Bytes));
	ASSERT_EQ(m_Player.Load(m_State.m_pStorage.get(), "legacy.demo", IStorage::TYPE_SAVE, false), 0);
	EXPECT_EQ(m_Player.BaseInfo()->m_LastTick, 153);
	ASSERT_TRUE(m_Player.Play());
	m_Player.Update(false);
	EXPECT_EQ(m_Player.BaseInfo()->m_CurrentTick, 153);
	EXPECT_TRUE(m_Player.BaseInfo()->m_Paused);
}
