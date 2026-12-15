#include <game/client/components/qmclient/smtc_process.h>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <future>
#include <thread>

using namespace std::chrono_literals;

// 由 testrunner 的同一可执行文件充当播放器，无需启动游戏、访问系统会话或改动真实音量。
int QmSmtcProcessProbe(int argc, const char **argv)
try
{
	using namespace QmSmtc;
	CChannel Channel(argc, argv);
	CSignal Local;
	SPlayback State;
	State.m_SessionGeneration = Channel.FirstGeneration();
	State.m_VolumeGeneration = State.m_SessionGeneration + 1;
	str_copy(State.m_aTitle, "测试曲目");
	const uint8_t aOriginal[] = {1, 2, 3, 255};
	const uint8_t aCircular[] = {1, 2, 3, 44};
	TAlbumArtUpdate Art(std::in_place, std::make_unique<SDecodedAlbumArt>(aOriginal, aCircular, 1, 1));
	Channel.Publish(State, {10000, 1000000, 30000, 0}, Art);

	if(!Channel.WaitForRequest(Local, 5000) || Channel.StopRequested().load())
		return 2;
	const auto Requests = Channel.TakeRequests();
	if(Requests.m_Count == 1 && Requests.m_aCommands[0] == ECommand::PlayPause)
	{
		// 模拟卡在系统播放控制里，确认父进程的关闭不依赖下一次轮询。
		str_copy(State.m_aTitle, "等待播放器");
		Channel.Publish(State, {}, {});
		Local.Wait(8000);
		return 4;
	}
	if(Requests.m_SessionGeneration != State.m_SessionGeneration || Requests.m_Count != 3 ||
		Requests.m_aCommands[0] != ECommand::Prev || Requests.m_aCommands[1] != ECommand::PlayPause ||
		Requests.m_aCommands[2] != ECommand::Next || !Requests.m_ReloadArt ||
		Requests.m_Volume.m_Generation != State.m_VolumeGeneration || Requests.m_Volume.m_Level != 0.25f)
		return 3;
	str_copy(State.m_aTitle, "已收到控制");
	Channel.Publish(State, {}, TAlbumArtUpdate(std::in_place));
	if(!Channel.WaitForRequest(Local, 5000) || Channel.StopRequested().load())
		return 0;
	// 收到第二批请求后直接退出，模拟没有机会清理或发送终止消息的媒体进程。
	std::_Exit(17);
}
catch(...)
{
	return 1;
}

namespace
{
	class CTestReceiver : public QmSmtc::CReceiver
	{
	public:
		std::atomic_bool m_Enabled{true};
		std::atomic_bool m_Stop{false};
		std::promise<void> m_Completed;
		uint64_t m_FirstSession = 0;
		uint64_t m_FirstVolume = 0;
		int m_Resets = 0;
		bool m_Acknowledged = false;
		bool m_DisableAfterReply = false;
		bool m_BlockPlayer = false;
		std::chrono::steady_clock::time_point m_DisabledAt{};

		QmSmtc::SRequests Collect() override
		{
			using QmSmtc::ECommand;
			QmSmtc::SRequests Requests;
			Requests.m_SessionGeneration = m_FirstSession;
			if(m_BlockPlayer)
			{
				Requests.m_aCommands[0] = ECommand::PlayPause;
				Requests.m_Count = 1;
				return Requests;
			}
			Requests.m_aCommands = {ECommand::Prev, ECommand::PlayPause, ECommand::Next};
			Requests.m_Count = 3;
			Requests.m_Volume = {m_FirstVolume, 0.25f};
			Requests.m_ReloadArt = true;
			return Requests;
		}

		void Receive(const QmSmtc::SPlayback &State, QmSmtc::TAlbumArtUpdate &Art) override
		{
			if(!m_FirstSession)
			{
				m_FirstSession = State.m_SessionGeneration;
				m_FirstVolume = State.m_VolumeGeneration;
				EXPECT_STREQ(State.m_aTitle, "测试曲目");
				EXPECT_EQ(State.m_PositionMs, 2);
				EXPECT_EQ(State.m_DurationMs, 99);
				ASSERT_TRUE(Art && *Art);
				EXPECT_EQ((*Art)->m_Original.m_pData[3], 255);
				EXPECT_EQ((*Art)->m_Circular.m_pData[3], 44);
			}
			else if(!m_Resets)
			{
				if(m_BlockPlayer)
				{
					EXPECT_STREQ(State.m_aTitle, "等待播放器");
					EXPECT_FALSE(Art);
				}
				else
				{
					EXPECT_STREQ(State.m_aTitle, "已收到控制");
					EXPECT_TRUE(Art && !*Art);
				}
				m_Acknowledged = true;
				if(m_DisableAfterReply)
				{
					m_DisabledAt = std::chrono::steady_clock::now();
					m_Enabled.store(false);
				}
			}
			else
			{
				EXPECT_TRUE(m_Acknowledged);
				EXPECT_NE(State.m_SessionGeneration, m_FirstSession);
				EXPECT_NE(State.m_VolumeGeneration, m_FirstVolume);
				EXPECT_STREQ(State.m_aTitle, "测试曲目");
				m_Stop.store(true);
				m_Completed.set_value();
			}
			m_Changed.Notify();
		}

		void Reset() override
		{
			++m_Resets;
			if(m_DisableAfterReply && !m_Enabled.load())
				m_Completed.set_value();
		}

		bool Run()
		{
			auto Completed = m_Completed.get_future();
			std::thread Thread([this] { Supervise(m_Enabled, m_Stop); });
			const auto Status = Completed.wait_for(12s);
			m_Stop.store(true);
			m_Changed.Notify();
			Thread.join();
			return Status == std::future_status::ready;
		}
	};
}

TEST(QmSmtcProcessIntegration, AbruptExitResetsPlaybackAndRestartsWithFreshGenerations)
{
	CTestReceiver Receiver;
	ASSERT_TRUE(Receiver.Run());
	EXPECT_TRUE(Receiver.m_Acknowledged);
	EXPECT_EQ(Receiver.m_Resets, 2);
}

TEST(QmSmtcProcessIntegration, DisablingMediaClosesTheChannelAndClearsPlayback)
{
	CTestReceiver Receiver;
	Receiver.m_DisableAfterReply = true;
	ASSERT_TRUE(Receiver.Run());
	EXPECT_TRUE(Receiver.m_Acknowledged);
	EXPECT_EQ(Receiver.m_Resets, 1);
}

TEST(QmSmtcProcessIntegration, ShutdownDoesNotWaitForBlockedPlayer)
{
	CTestReceiver Receiver;
	Receiver.m_BlockPlayer = true;
	Receiver.m_DisableAfterReply = true;
	ASSERT_TRUE(Receiver.Run());
	ASSERT_TRUE(Receiver.m_Acknowledged);
	EXPECT_EQ(Receiver.m_Resets, 1);
	EXPECT_LT(std::chrono::steady_clock::now() - Receiver.m_DisabledAt, 4s);
}
