#include <base/sphore.h>

#include <engine/shared/config.h>

#if defined(CONF_VIDEORECORDER) && !defined(BACKEND_NO_SDL)
#include <engine/shared/video.h>
#endif

#include <gtest/gtest.h>
#include <test/support/async_io_wait.h>
#include <test/support/thread_creation_probe.h>
#include <test/support/threaded_graphics_backend.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>

#if !defined(CONF_PLATFORM_EMSCRIPTEN)
namespace
{
	enum class EWarningFailure
	{
		NONE,
		ALLOCATION,
		UNKNOWN,
	};

	class CWarningProcessor : public CGraphicsBackend_Threaded::ICommandProcessor
	{
	public:
		SGfxErrorContainer m_Error;
		SGfxWarningContainer m_Warning;
		std::shared_ptr<CThreadCreationProbe::CCounts> m_pCounts;
		EWarningFailure m_Failure = EWarningFailure::NONE;
		int m_RunCount = 0;
		mutable int m_WarningReads = 0;
		mutable int m_CompletedAtWarningRead = -1;

		void RunBuffer(CCommandBuffer *) override { ++m_RunCount; }
		const SGfxErrorContainer &GetError() const override { return m_Error; }
		void ClearError() override { m_Error = {}; }
		void ErroneousCleanup() override {}
		const SGfxWarningContainer &GetWarning() const override
		{
			++m_WarningReads;
			if(m_pCounts)
				m_CompletedAtWarningRead = m_pCounts->m_Completed.load();
			if(m_Failure == EWarningFailure::ALLOCATION)
				throw std::bad_alloc();
			if(m_Failure == EWarningFailure::UNKNOWN)
				throw 7;
			return m_Warning;
		}
	};

	class CFrameProcessor final : public CWarningProcessor
	{
	public:
		std::promise<void> m_WorldStarted, m_ReleaseWorld, m_EndStarted, m_ReleaseEnd;
		CCommandBuffer *m_pWorld = nullptr;
		CCommandBuffer *m_pEnd = nullptr;
		bool m_FailWorld = false;
		bool m_PresentEnd = false;
		bool m_TimedOut = false;

		void RunBuffer(CCommandBuffer *pBuffer) override
		{
			++m_RunCount;
			if(m_RunCount == 1)
			{
				m_pWorld = pBuffer;
				m_WorldStarted.set_value();
				m_TimedOut = m_ReleaseWorld.get_future().wait_for(std::chrono::seconds(2)) != std::future_status::ready;
				if(m_FailWorld)
					m_Error.m_ErrorType = GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED;
			}
			else if(m_RunCount == 2)
			{
				m_pEnd = pBuffer;
				m_EndStarted.set_value();
				m_TimedOut |= m_ReleaseEnd.get_future().wait_for(std::chrono::seconds(2)) != std::future_status::ready;
				pBuffer->m_FramePresented = m_PresentEnd;
			}
		}
	};

#if defined(CONF_VIDEORECORDER) && !defined(BACKEND_NO_SDL)
	class CWindowRecordingProbe final : public IVideo
	{
	public:
		std::atomic<int> m_Captures{0};
		CTestGraphicsBackend *m_pBackend = nullptr;

		CWindowRecordingProbe() { ms_pCurrentVideo = this; }
		~CWindowRecordingProbe() override { ms_pCurrentVideo = nullptr; }
		bool Start() override { return true; }
		void Stop() override {}
		void Pause(bool) override {}
		bool IsRecording() const override { return true; }
		bool HasError() const override { return false; }
		bool HasAudio() const override { return false; }
		void NextVideoFrame() override { ADD_FAILURE() << "unexpected video timeline update"; }
		void NextVideoFrameThread() override
		{
			EXPECT_FALSE(m_pBackend->IsIdle());
			++m_Captures;
		}
		void NextAudioFrame(ISoundMixFunc) override { ADD_FAILURE() << "unexpected audio frame"; }
		void NextAudioFrameTimeline(ISoundMixFunc) override { ADD_FAILURE() << "unexpected audio timeline update"; }
		int64_t Time() const override { return 0; }
		double LocalTime() const override { return 0; }
		void SetLocalStartTime(int64_t) override {}
	};
#endif

	// 关闭异常立即结束隔离测试进程，避免再次调用半关闭状态的析构路径。
	void StopBackend(CTestGraphicsBackend &Backend)
	{
		try
		{
			Backend.Stop();
		}
		catch(...)
		{
			std::_Exit(2);
		}
	}

	// 关闭回归可能留下等待线程；只在隔离测试进程内执行，并限制等待时间。
	template<typename F>
	void RunShutdownScenario(F &&Shutdown)
	{
		const bool Completed = WaitForAsyncIo([Scenario = std::forward<F>(Shutdown)]() mutable {
			try
			{
				Scenario();
			}
			catch(...)
			{
				std::_Exit(2);
			}
		});
		std::_Exit(Completed && !::testing::Test::HasFailure() ? 0 : 1);
	}

	class GraphicsThreadShutdownDeathTest : public ::testing::Test
	{
		void SetUp() override
		{
			GTEST_FLAG_SET(death_test_style, "threadsafe");
		}
	};

	void CheckWarningFailure(EWarningFailure Failure)
	{
		auto pCounts = std::make_shared<CThreadCreationProbe::CCounts>();
		CThreadCreationProbe Probe(pCounts, 0);
		CWarningProcessor Processor;
		Processor.m_Failure = Failure;
		CTestGraphicsBackend Backend;
		ASSERT_TRUE(Backend.Start(Processor, CThreadCreationProbe::Create));
		StopBackend(Backend);
		EXPECT_EQ(pCounts->m_Completed.load(), 1);
		EXPECT_EQ(Processor.m_WarningReads, 1);
		Processor.m_Error.m_ErrorType = GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED;
		EXPECT_FALSE(Backend.HasFatalError());
		EXPECT_FALSE(Backend.TakeFatalError());
		CCommandBuffer Buffer(128, 128);
		Backend.RunBuffer(&Buffer);
		Backend.WaitForIdle();
		EXPECT_EQ(Processor.m_RunCount, 0);
		std::vector<std::string> vWarnings{"caller contents"};
		EXPECT_FALSE(Backend.GetWarning(vWarnings));
		EXPECT_EQ(vWarnings, (std::vector<std::string>{"caller contents"}));
	}
}

TEST_F(GraphicsThreadShutdownDeathTest, WarningsSurviveProcessorDestructionAndAreConsumedOnce)
{
	ASSERT_EXIT(RunShutdownScenario([] {
		CTestGraphicsBackend Backend;
		{
			CWarningProcessor Processor;
			Processor.m_Warning = {GFX_WARNING_TYPE_INIT_FAILED, {"fallback backend", "driver advice"}};
			ASSERT_TRUE(Backend.Start(Processor));
			StopBackend(Backend);
		}
		std::vector<std::string> vWarnings{"caller contents"};
		ASSERT_TRUE(Backend.GetWarning(vWarnings));
		EXPECT_EQ(vWarnings, (std::vector<std::string>{"fallback backend", "driver advice"}));
		EXPECT_FALSE(Backend.GetWarning(vWarnings));
		EXPECT_EQ(vWarnings, (std::vector<std::string>{"fallback backend", "driver advice"}));
	}),
		::testing::ExitedWithCode(0), "");
}

TEST_F(GraphicsThreadShutdownDeathTest, ThreadFinishesBeforeWarningsAreRead)
{
	ASSERT_EXIT(RunShutdownScenario([] {
		auto pCounts = std::make_shared<CThreadCreationProbe::CCounts>();
		CThreadCreationProbe Probe(pCounts, 0);
		CWarningProcessor Processor;
		Processor.m_pCounts = pCounts;
		CTestGraphicsBackend Backend;
		ASSERT_TRUE(Backend.Start(Processor, CThreadCreationProbe::Create));
		CCommandBuffer Buffer(128, 128);
		Backend.RunBuffer(&Buffer);
		Backend.WaitForIdle();
		StopBackend(Backend);
		EXPECT_EQ(Processor.m_CompletedAtWarningRead, 1);
		EXPECT_EQ(Processor.m_RunCount, 1);
		EXPECT_EQ(Processor.m_WarningReads, 1);
	}),
		::testing::ExitedWithCode(0), "");
}

TEST_F(GraphicsThreadShutdownDeathTest, AllocationExceptionStillCompletesShutdown)
{
	ASSERT_EXIT(RunShutdownScenario([] { CheckWarningFailure(EWarningFailure::ALLOCATION); }), ::testing::ExitedWithCode(0), "");
}

TEST_F(GraphicsThreadShutdownDeathTest, UnknownExceptionStillCompletesShutdown)
{
	ASSERT_EXIT(RunShutdownScenario([] { CheckWarningFailure(EWarningFailure::UNKNOWN); }), ::testing::ExitedWithCode(0), "");
}

TEST_F(GraphicsThreadShutdownDeathTest, FailedWarningSnapshotKeepsPreviousCompleteWarning)
{
	ASSERT_EXIT(RunShutdownScenario([] {
		CWarningProcessor Previous;
		Previous.m_Warning = {GFX_WARNING_TYPE_INIT_FAILED, {"first warning", "first advice"}};
		CWarningProcessor Failing;
		Failing.m_Warning = {GFX_WARNING_LOW_ON_MEMORY, {"unpublished warning"}};
		Failing.m_Failure = EWarningFailure::ALLOCATION;
		CTestGraphicsBackend Backend(Previous);
		StopBackend(Backend);
		ASSERT_TRUE(Backend.Start(Failing));
		StopBackend(Backend);
		std::vector<std::string> vWarnings;
		ASSERT_TRUE(Backend.GetWarning(vWarnings));
		EXPECT_EQ(vWarnings, (std::vector<std::string>{"first warning", "first advice"}));
	}),
		::testing::ExitedWithCode(0), "");
}

TEST_F(GraphicsThreadShutdownDeathTest, RestartAfterWarningFailureExecutesCommandsAndPublishesNewWarning)
{
	ASSERT_EXIT(RunShutdownScenario([] {
		auto pCounts = std::make_shared<CThreadCreationProbe::CCounts>();
		CThreadCreationProbe Probe(pCounts, 0);
		CWarningProcessor Failing;
		Failing.m_Failure = EWarningFailure::ALLOCATION;
		CWarningProcessor Healthy;
		Healthy.m_Warning = {GFX_WARNING_TYPE_INIT_FAILED, {"new backend warning"}};
		CTestGraphicsBackend Backend;
		ASSERT_TRUE(Backend.Start(Failing, CThreadCreationProbe::Create));
		StopBackend(Backend);
		ASSERT_TRUE(Backend.Start(Healthy, CThreadCreationProbe::Create));
		CCommandBuffer Buffer(128, 128);
		Backend.RunBuffer(&Buffer);
		Backend.WaitForIdle();
		StopBackend(Backend);
		EXPECT_EQ(pCounts->m_Completed.load(), 2);
		EXPECT_EQ(Healthy.m_RunCount, 1);
		std::vector<std::string> vWarnings;
		ASSERT_TRUE(Backend.GetWarning(vWarnings));
		EXPECT_EQ(vWarnings, (std::vector<std::string>{"new backend warning"}));
	}),
		::testing::ExitedWithCode(0), "");
}

TEST_F(GraphicsThreadShutdownDeathTest, DiagnosticsBelongToTheSubmittedFrameUntilItsOverlayFinishes)
{
	ASSERT_EXIT(RunShutdownScenario([] {
		CCommandBuffer World(128, 128), End(128, 128);
		CFrameProcessor Processor;
		CTestGraphicsBackend Backend(Processor);
		const int Input = g_Config.m_QmInputLatencyProbe, Trace = g_Config.m_QmGraphicsTrace;
		g_Config.m_QmInputLatencyProbe = 2;
		g_Config.m_QmGraphicsTrace = 1;
		Backend.RunBuffer(&World);
		ASSERT_EQ(Processor.m_WorldStarted.get_future().wait_for(std::chrono::seconds(1)), std::future_status::ready);
		g_Config.m_QmInputLatencyProbe = 0;
		g_Config.m_QmGraphicsTrace = 3;
		ASSERT_TRUE(Backend.TryQueueFrameEnd(&World, &End));
		Processor.m_ReleaseWorld.set_value();
		ASSERT_EQ(Processor.m_EndStarted.get_future().wait_for(std::chrono::seconds(1)), std::future_status::ready);
		Processor.m_ReleaseEnd.set_value();
		Backend.WaitForIdle();
		EXPECT_TRUE(World.m_FrameDiagnostics.m_InputGpuTimestamps);
		EXPECT_TRUE(End.m_FrameDiagnostics.m_InputGpuTimestamps);
		EXPECT_EQ(End.m_FrameDiagnostics.m_GraphicsTrace, 1);

		World.Reset();
		EXPECT_FALSE(World.m_FrameDiagnostics.m_InputGpuTimestamps);
		Backend.RunBuffer(&World);
		Backend.WaitForIdle();
		EXPECT_FALSE(World.m_FrameDiagnostics.m_InputGpuTimestamps);
		EXPECT_EQ(World.m_FrameDiagnostics.m_GraphicsTrace, 3);
		g_Config.m_QmInputLatencyProbe = Input;
		g_Config.m_QmGraphicsTrace = Trace;
		StopBackend(Backend);
		EXPECT_FALSE(Processor.m_TimedOut);
	}),
		::testing::ExitedWithCode(0), "");
}

TEST_F(GraphicsThreadShutdownDeathTest, FrameEndFollowsOnlyItsOwnWorldAndKeepsTheBackendBusy)
{
	ASSERT_EXIT(RunShutdownScenario([] {
		CCommandBuffer World(128, 128), End(128, 128), Other(128, 128);
		CFrameProcessor Processor;
		CTestGraphicsBackend Backend(Processor);
		EXPECT_FALSE(Backend.TryQueueFrameEnd(&World, &End));
		Backend.RunBuffer(&World);
		ASSERT_EQ(Processor.m_WorldStarted.get_future().wait_for(std::chrono::seconds(1)), std::future_status::ready);
		EXPECT_FALSE(Backend.TryQueueFrameEnd(&Other, &End));
		EXPECT_FALSE(Backend.TryQueueFrameEnd(&World, &World));
		EXPECT_TRUE(Backend.TryQueueFrameEnd(&World, &End));
		EXPECT_FALSE(Backend.TryQueueFrameEnd(&World, &Other));
		EXPECT_FALSE(Backend.IsIdle());
		Processor.m_ReleaseWorld.set_value();
		ASSERT_EQ(Processor.m_EndStarted.get_future().wait_for(std::chrono::seconds(1)), std::future_status::ready);
		EXPECT_FALSE(Backend.IsIdle());
		EXPECT_FALSE(Backend.TryQueueFrameEnd(&World, &Other));
		Processor.m_ReleaseEnd.set_value();
		Backend.WaitForIdle();
		EXPECT_TRUE(Backend.IsIdle());
		StopBackend(Backend);
		EXPECT_FALSE(Processor.m_TimedOut);
		EXPECT_EQ(Processor.m_RunCount, 2);
		EXPECT_EQ(Processor.m_pWorld, &World);
		EXPECT_EQ(Processor.m_pEnd, &End);
	}),
		::testing::ExitedWithCode(0), "");
}

#if defined(CONF_VIDEORECORDER) && !defined(BACKEND_NO_SDL)
TEST_F(GraphicsThreadShutdownDeathTest, WindowRecordingOnlyConsumesAPresentedFrameEnd)
{
	ASSERT_EXIT(RunShutdownScenario([] {
		ASSERT_EQ(IVideo::Current(), nullptr);
		CWindowRecordingProbe Recording;
		CCommandBuffer World(128, 128), End(128, 128), Upload(128, 128);
		CFrameProcessor Processor;
		Processor.m_PresentEnd = true;
		CTestGraphicsBackend Backend(Processor);
		Recording.m_pBackend = &Backend;
		Backend.RunBuffer(&World);
		ASSERT_EQ(Processor.m_WorldStarted.get_future().wait_for(std::chrono::seconds(1)), std::future_status::ready);
		ASSERT_TRUE(Backend.TryQueueFrameEnd(&World, &End));
		Processor.m_ReleaseWorld.set_value();
		ASSERT_EQ(Processor.m_EndStarted.get_future().wait_for(std::chrono::seconds(1)), std::future_status::ready);
		EXPECT_EQ(Recording.m_Captures.load(), 0);
		Processor.m_ReleaseEnd.set_value();
		Backend.WaitForIdle();
		EXPECT_EQ(Recording.m_Captures.load(), 1);

		Backend.RunBuffer(&Upload);
		Backend.WaitForIdle();
		EXPECT_EQ(Recording.m_Captures.load(), 1);
		End.Reset();
		Backend.RunBuffer(&End);
		Backend.WaitForIdle();
		EXPECT_EQ(Recording.m_Captures.load(), 1);
		StopBackend(Backend);
		EXPECT_FALSE(Processor.m_TimedOut);
	}),
		::testing::ExitedWithCode(0), "");
}
#endif

TEST_F(GraphicsThreadShutdownDeathTest, AllIdleWaitersObserveFinishedOverlayBeforeBuffersAreReused)
{
	ASSERT_EXIT(RunShutdownScenario([] {
		CCommandBuffer World(128, 128), End(128, 128);
		CFrameProcessor Processor;
		Processor.m_PresentEnd = true;
		CTestGraphicsBackend Backend(Processor);
		Backend.RunBuffer(&World);
		ASSERT_EQ(Processor.m_WorldStarted.get_future().wait_for(std::chrono::seconds(1)), std::future_status::ready);
		ASSERT_TRUE(Backend.TryQueueFrameEnd(&World, &End));

		std::promise<void> FirstWaiting, SecondWaiting;
		auto WaitForPresentation = [&](std::promise<void> &Started) {
			Started.set_value();
			Backend.WaitForIdle();
			return End.m_FramePresented && Backend.IsIdle();
		};
		auto First = std::async(std::launch::async, [&] { return WaitForPresentation(FirstWaiting); });
		auto Second = std::async(std::launch::async, [&] { return WaitForPresentation(SecondWaiting); });
		EXPECT_EQ(FirstWaiting.get_future().wait_for(std::chrono::seconds(1)), std::future_status::ready);
		EXPECT_EQ(SecondWaiting.get_future().wait_for(std::chrono::seconds(1)), std::future_status::ready);
		Processor.m_ReleaseWorld.set_value();
		EXPECT_EQ(Processor.m_EndStarted.get_future().wait_for(std::chrono::seconds(1)), std::future_status::ready);
		EXPECT_EQ(First.wait_for(std::chrono::seconds(0)), std::future_status::timeout);
		EXPECT_EQ(Second.wait_for(std::chrono::seconds(0)), std::future_status::timeout);
		Processor.m_ReleaseEnd.set_value();
		ASSERT_EQ(First.wait_for(std::chrono::seconds(1)), std::future_status::ready);
		ASSERT_EQ(Second.wait_for(std::chrono::seconds(1)), std::future_status::ready);
		EXPECT_TRUE(First.get());
		EXPECT_TRUE(Second.get());
		EXPECT_FALSE(Backend.TryQueueFrameEnd(&World, &End));

		End.Reset();
		Backend.RunBuffer(&End);
		Backend.WaitForIdle();
		EXPECT_EQ(Processor.m_RunCount, 3);
		EXPECT_FALSE(Processor.m_TimedOut);
		StopBackend(Backend);
	}),
		::testing::ExitedWithCode(0), "");
}

TEST_F(GraphicsThreadShutdownDeathTest, ShutdownDrainsAcceptedFrameEndBeforeRestart)
{
	ASSERT_EXIT(RunShutdownScenario([] {
		CCommandBuffer World(128, 128), End(128, 128), Next(128, 128);
		CFrameProcessor First;
		CWarningProcessor Second;
		CTestGraphicsBackend Backend(First);
		Backend.RunBuffer(&World);
		ASSERT_EQ(First.m_WorldStarted.get_future().wait_for(std::chrono::seconds(1)), std::future_status::ready);
		ASSERT_TRUE(Backend.TryQueueFrameEnd(&World, &End));
		First.m_ReleaseEnd.set_value();
		First.m_ReleaseWorld.set_value();
		StopBackend(Backend);
		EXPECT_FALSE(First.m_TimedOut);
		EXPECT_EQ(First.m_RunCount, 2);
		EXPECT_EQ(First.m_pEnd, &End);
		EXPECT_FALSE(Backend.TryQueueFrameEnd(&World, &End));
		ASSERT_TRUE(Backend.Start(Second));
		Backend.RunBuffer(&Next);
		StopBackend(Backend);
		EXPECT_EQ(Second.m_RunCount, 1);
	}),
		::testing::ExitedWithCode(0), "");
}

TEST_F(GraphicsThreadShutdownDeathTest, WorldFailureCompletesUnexecutedFrameEndReadbacksExactlyOnce)
{
	ASSERT_EXIT(RunShutdownScenario([] {
		CSemaphore Completion;
		CCommandBuffer World(128, 128), End(256, 128);
		CCommandBuffer::SCommand_RenderTarget_Readback Readback;
		Readback.m_pCompletion = &Completion;
		ASSERT_TRUE(End.AddCommandUnsafe(Readback));
		CFrameProcessor Processor;
		Processor.m_FailWorld = true;
		CTestGraphicsBackend Backend(Processor);
		Backend.RunBuffer(&World);
		ASSERT_EQ(Processor.m_WorldStarted.get_future().wait_for(std::chrono::seconds(1)), std::future_status::ready);
		ASSERT_TRUE(Backend.TryQueueFrameEnd(&World, &End));
		EXPECT_FALSE(Completion.TryWait());
		Processor.m_ReleaseWorld.set_value();
		Backend.WaitForIdle();
		EXPECT_TRUE(Backend.HasFatalError());
		EXPECT_TRUE(Completion.TryWait());
		End.Reset();
		EXPECT_FALSE(Completion.TryWait());
		StopBackend(Backend);
		EXPECT_FALSE(Processor.m_TimedOut);
		EXPECT_EQ(Processor.m_RunCount, 1);
	}),
		::testing::ExitedWithCode(0), "");
}

TEST_F(GraphicsThreadShutdownDeathTest, EmptySnapshotReplacesAnUndeliveredWarning)
{
	ASSERT_EXIT(RunShutdownScenario([] {
		CWarningProcessor Previous;
		Previous.m_Warning = {GFX_WARNING_TYPE_INIT_FAILED, {"previous warning"}};
		CWarningProcessor Healthy;
		CTestGraphicsBackend Backend(Previous);
		StopBackend(Backend);
		ASSERT_TRUE(Backend.Start(Healthy));
		StopBackend(Backend);
		std::vector<std::string> vWarnings{"caller contents"};
		EXPECT_FALSE(Backend.GetWarning(vWarnings));
		EXPECT_EQ(vWarnings, (std::vector<std::string>{"caller contents"}));
	}),
		::testing::ExitedWithCode(0), "");
}
#endif
