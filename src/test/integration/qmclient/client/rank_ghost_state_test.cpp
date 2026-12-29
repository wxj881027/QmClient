#include <base/mem.h>
#include <base/str.h>

#include <engine/client.h>
#include <engine/engine.h>
#include <engine/http.h>
#include <engine/shared/jobs.h>
#include <engine/shared/network.h>
#include <engine/shared/snapshot.h>
#include <engine/storage.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/rank_demo_cache.h>
#include <game/client/components/qmclient/rank_ghost.h>

#include <gtest/gtest.h>
#include <test/support/demo_storage_state.h>
#include <test/support/qm_ui_test_client.h>
#include <test/test.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

struct CRankGhostTestAccess
{
	static void SetHooks(CRankGhost &Ghost, SRankGhostTestHooks *pHooks) { Ghost.m_pTestHooks = pHooks; }
	static void CancelManifestIO(CRankGhost &Ghost) { Ghost.CancelManifestIO(); }
};

namespace
{
	class CRankGhostStateClient final : public qm_ui_test::CTestUiClient
	{
		char m_aMap[64] = "Test Map";

	public:
		CRankGhostStateClient() { m_State = STATE_OFFLINE; }
		const char *GetCurrentMap() const override { return m_aMap; }
	};

	class CRankGhostStateRequest final : public IHttpRequest
	{
		bool m_Aborted = false;
		int m_Kind;

	public:
		CRankGhostStateRequest(const char *pUrl, IStorage *pStorage, const char *pFile, int Kind) :
			IHttpRequest(pUrl), m_Kind(Kind)
		{
			LogProgress(HTTPLOG::NONE);
			if(Kind == RANK_GHOST_TEST_REQUEST_GET_BOTH)
				WriteToFileAndMemory(pStorage, pFile, IStorage::TYPE_SAVE);
			else if(Kind == RANK_GHOST_TEST_REQUEST_GET_FILE)
				WriteToFile(pStorage, pFile, IStorage::TYPE_SAVE);
		}
		int Kind() const { return m_Kind; }
		void Header(const char *) override {}
		bool Start()
		{
			if(!BeforeInit())
			{
				OnCompletionInternal(EHttpState::ERROR);
				return false;
			}
			m_State = EHttpState::RUNNING;
			return true;
		}
		void Complete(std::string_view Body, int Status = 200, EHttpState State = EHttpState::DONE, std::optional<int64_t> LastModified = std::nullopt)
		{
			if(m_State != EHttpState::RUNNING && !Start())
				return;
			m_StatusCode = Status;
			if(LastModified)
				m_ResultLastModified = LastModified;
			if(!Body.empty())
				ASSERT_EQ(OnData(Body.data(), Body.size()), Body.size());
			OnCompletionInternal(State);
		}
		void Abort() override
		{
			m_Aborted = true;
			if(m_State == EHttpState::QUEUED)
				m_State = EHttpState::RUNNING;
			if(!Done())
				OnCompletionInternal(EHttpState::ABORTED);
		}
		bool Aborted() const { return m_Aborted; }
		const char *Dest() const { return m_aDest; }
		const char *TemporaryPath() const { return m_aDestAbsoluteTmp; }
		bool OwnsTemporaryFile() const { return m_File != nullptr; }
	};

	class CRankGhostStateHttp final : public IHttp
	{
	public:
		std::vector<std::shared_ptr<CRankGhostStateRequest>> m_vRequests;
		void Run(std::shared_ptr<IHttpRequest> pRequest) override
		{
			auto pActual = std::static_pointer_cast<CRankGhostStateRequest>(pRequest);
			ASSERT_TRUE(pActual->Start());
			m_vRequests.push_back(std::move(pActual));
		}
		bool HasIpresolveBug() const override { return false; }
		std::shared_ptr<CRankGhostStateRequest> Find(const char *pNeedle, size_t Start = 0) const
		{
			for(size_t i = Start; i < m_vRequests.size(); i++)
				if(str_find(m_vRequests[i]->Url(), pNeedle) != nullptr)
					return m_vRequests[i];
			return nullptr;
		}
		std::shared_ptr<CRankGhostStateRequest> FindLast(const char *pNeedle) const
		{
			for(size_t i = m_vRequests.size(); i > 0; i--)
				if(str_find(m_vRequests[i - 1]->Url(), pNeedle) != nullptr)
					return m_vRequests[i - 1];
			return nullptr;
		}
	};

	class CRankGhostStateEngine final : public IEngine
	{
	public:
		std::vector<std::shared_ptr<IJob>> m_vQueued;
		bool m_Accept = true;
		void Init() override {}
		void ShutdownJobs() override {}
		void SetAdditionalLogger(std::shared_ptr<ILogger> &&) override {}
		void AddJob(std::shared_ptr<IJob> pJob) override { (void)TryAddJob(std::move(pJob)); }
		bool TryAddJob(std::shared_ptr<IJob> pJob) override
		{
			if(!m_Accept)
				return false;
			m_vQueued.push_back(std::move(pJob));
			return true;
		}
		void RunJobs()
		{
			if(m_vQueued.empty())
				return;
			CJobPool Pool;
			ASSERT_TRUE(Pool.TryInit(1));
			auto vJobs = std::move(m_vQueued);
			m_vQueued.clear();
			for(const auto &pJob : vJobs)
				ASSERT_TRUE(Pool.TryAdd(pJob));
			const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
			for(const auto &pJob : vJobs)
			{
				while(!pJob->Finished() && std::chrono::steady_clock::now() < Deadline)
					std::this_thread::yield();
				ASSERT_TRUE(pJob->Finished());
			}
			Pool.Shutdown();
		}
	};

	class CRankGhostStateTest : public ::testing::Test
	{
	protected:
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage = m_Info.CreateTestStorage();
		CDemoStorageState m_DemoSource;
		CRankGhostStateClient m_Client;
		CRankGhostStateHttp m_Http;
		CRankGhostStateEngine m_Engine;
		CRankGhost m_Ghost;
		SRankGhostTestHooks m_Hooks{};
		std::vector<std::string> m_vEchoes;
		std::vector<std::pair<int, std::string>> m_vToasts;
		int m_PublishedSlots = 0;
		int m_UnloadedSlots = 0;
		int m_Refreshes = 0;
		int m_RenderStarts = 0;

		static void HookEcho(void *pUser, const char *pMessage)
		{
			static_cast<CRankGhostStateTest *>(pUser)->m_vEchoes.emplace_back(pMessage);
		}
		static void HookToast(void *pUser, int Kind, const char *pMessage)
		{
			static_cast<CRankGhostStateTest *>(pUser)->m_vToasts.emplace_back(Kind, pMessage);
		}
		static std::unique_ptr<IHttpRequest> HookCreateRequest(void *pUser, int Kind, const char *pUrl, const char *pFile)
		{
			auto *pSelf = static_cast<CRankGhostStateTest *>(pUser);
			return std::make_unique<CRankGhostStateRequest>(pUrl, pSelf->m_pStorage.get(), pFile, Kind);
		}
		static bool HookMapInfo(void *pUser, char *pName, size_t NameSize, SHA256_DIGEST *pSha, unsigned *pCrc)
		{
			(void)pUser;
			str_copy(pName, "Test Map", NameSize);
			if(pSha != nullptr)
			{
				mem_zero(pSha, sizeof(*pSha));
				(*pSha).data[0] = 0x42;
			}
			if(pCrc != nullptr)
				*pCrc = 7;
			return true;
		}
		static int HookFreeSlots(void *) { return 8; }
		static int HookPublish(void *pUser, void *)
		{
			return static_cast<CRankGhostStateTest *>(pUser)->m_PublishedSlots++;
		}
		static void HookUnload(void *pUser, int)
		{
			++static_cast<CRankGhostStateTest *>(pUser)->m_UnloadedSlots;
		}
		static void HookRefresh(void *pUser)
		{
			++static_cast<CRankGhostStateTest *>(pUser)->m_Refreshes;
		}
		static void HookStartRender(void *pUser, int)
		{
			++static_cast<CRankGhostStateTest *>(pUser)->m_RenderStarts;
		}
		static int HookLastRaceTick(void *) { return -1; }

		void SetUp() override
		{
			ASSERT_NE(m_pStorage, nullptr);
			CNetBase::Init();
			m_Hooks.m_pUser = this;
			m_Hooks.m_pStorage = m_pStorage.get();
			m_Hooks.m_pHttp = &m_Http;
			m_Hooks.m_pEngine = &m_Engine;
			m_Hooks.m_pClient = &m_Client;
			m_Hooks.m_pEcho = HookEcho;
			m_Hooks.m_pToast = HookToast;
			m_Hooks.m_pCreateRequest = HookCreateRequest;
			m_Hooks.m_pGetMapInfo = HookMapInfo;
			m_Hooks.m_pFreeGhostSlots = HookFreeSlots;
			m_Hooks.m_pPublishGhost = HookPublish;
			m_Hooks.m_pUnloadGhost = HookUnload;
			m_Hooks.m_pRefreshGhostList = HookRefresh;
			m_Hooks.m_pStartRenderGhost = HookStartRender;
			m_Hooks.m_pLastRaceTick = HookLastRaceTick;
			CRankGhostTestAccess::SetHooks(m_Ghost, &m_Hooks);
		}
		void TearDown() override
		{
			m_Ghost.OnShutdown();
		}
		void Pump()
		{
			m_Ghost.OnUpdate();
			m_Engine.RunJobs();
			m_Ghost.OnUpdate();
		}
		const char *ManifestBody() const
		{
			return R"({"status":"ok","map":"Test Map","rank":1,"ts":1700,"time":"12.00","demo":"test-demo-v1.demo.gz","cid":0,"names":["Runner"]})";
		}
		std::string CreateDemo()
		{
			unsigned char aMap[] = {'m', 'a', 'p', 'b', 'y', 't', 'e', 's'};
			CDemoRecorder &Recorder = m_DemoSource.m_Recorder;
			EXPECT_EQ(Recorder.Start(m_DemoSource.m_pStorage.get(), "fixture.demo", "test", "Test Map", SHA256_DIGEST{}, 0, "client", sizeof(aMap), aMap, nullptr, nullptr, nullptr), 0);
			for(int Tick = 100; Tick < 130; ++Tick)
			{
				CSnapshotBuilder Builder;
				Builder.Init();
				CNetObj_PlayerInfo Info{};
				Info.m_Local = 1;
				Info.m_ClientId = 0;
				Info.m_Team = 0;
				Builder.NewItem(NETOBJTYPE_PLAYERINFO, 0, &Info, sizeof(Info));
				CNetObj_Character Char{};
				Char.m_Tick = Tick;
				Char.m_X = 100 * 32 + (Tick - 100);
				Char.m_Y = 200 * 32;
				Char.m_Weapon = 0;
				Char.m_AttackTick = Tick;
				Builder.NewItem(NETOBJTYPE_CHARACTER, 0, &Char, sizeof(Char));
				CNetEvent_Spawn Spawn{};
				Builder.NewItem(NETEVENTTYPE_SPAWN, 0, &Spawn, sizeof(Spawn));
				CSnapshotBuffer Buffer;
				const int Size = Builder.Finish(&Buffer);
				EXPECT_GT(Size, 0);
				Recorder.RecordSnapshot(Tick, Buffer.AsSnapshot(), Size, Tick == 100);
			}
			EXPECT_EQ(Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), 0);
			return m_DemoSource.Read("fixture.demo");
		}
		void StartManifestLookup()
		{
			m_Ghost.RequestCurrentMapGhost(1);
			m_Ghost.OnUpdate();
		}
		void CompleteManifest(const std::string &Body = "", int Status = 200, std::optional<int64_t> LastModified = std::nullopt)
		{
			auto pRequest = m_Http.FindLast("watchable.jsonl");
			ASSERT_NE(pRequest, nullptr);
			pRequest->Complete(Body.empty() ? std::string_view(ManifestBody()) : std::string_view(Body), Status, EHttpState::DONE, LastModified);
		}
		std::string MultiManifestBody() const
		{
			std::string Body;
			for(int i = 0; i < 5; ++i)
			{
				if(!Body.empty())
					Body += "\n";
				Body += "{\"status\":\"ok\",\"map\":\"Other Map\",\"rank\":1,\"ts\":";
				Body += "170";
				Body += char('0' + i);
				Body += ",\"time\":\"12.00\",\"demo\":\"x";
				Body += char('0' + i);
				Body += ".demo.gz\",\"cid\":0,\"names\":[\"Run\"]}";
			}
			return Body;
		}
		std::shared_ptr<CRankGhostStateRequest> FindDemo(const char *pDemo) const
		{
			std::string Needle = "/demos/";
			Needle += pDemo;
			return m_Http.FindLast(Needle.c_str());
		}
		bool DemoCached(const char *pDemo) const
		{
			for(const auto &Entry : m_Ghost.CollectRankEntries("Other Map", 1))
			{
				if(Entry.m_Demo != pDemo)
					continue;
				char aPath[IO_MAX_PATH_LENGTH];
				return m_Ghost.IsEntryDemoCached(Entry, aPath, sizeof(aPath));
			}
			return false;
		}
		void PumpUntilIdle(int Max = 12)
		{
			for(int i = 0; i < Max && m_Ghost.IsBusy(); ++i)
				Pump();
		}
		void PumpUntilGhostLoaded(int Max = 12)
		{
			for(int i = 0; i < Max && !m_Ghost.IsGhostLoaded(); ++i)
				Pump();
		}
		void WriteFile(const char *pPath, const std::string &Content)
		{
			IOHANDLE File = m_pStorage->OpenFile(pPath, IOFLAG_WRITE, IStorage::TYPE_SAVE);
			ASSERT_NE(File, nullptr);
			ASSERT_EQ(io_write(File, Content.data(), static_cast<unsigned>(Content.size())), Content.size());
			ASSERT_EQ(io_close(File), 0);
		}
	};
}

TEST_F(CRankGhostStateTest, ManifestGetParsesEntriesAndStartsLookup)
{
	StartManifestLookup();
	const size_t Requests = m_Http.m_vRequests.size();
	ASSERT_EQ(Requests, 1U);
	CompleteManifest("", 200, 123);
	Pump();
	EXPECT_EQ(m_Ghost.ManifestState(), CRankGhost::EManifestState::READY);
	ASSERT_EQ(m_Ghost.CollectRankEntries("Test Map", 1).size(), 1U);
	EXPECT_NE(m_Http.Find("/demos/test-demo-v1.demo.gz"), nullptr);
}

TEST_F(CRankGhostStateTest, ManifestHeadUnchangedSkipsBodyDownloadAndFallbackWorks)
{
	StartManifestLookup();
	CompleteManifest("", 200, 123);
	Pump();
	ASSERT_EQ(m_Ghost.ManifestState(), CRankGhost::EManifestState::READY);
	const size_t AfterGet = m_Http.m_vRequests.size();

	// 已加载且带 Last-Modified：头部校验优先，时间未变时不再拉正文。
	m_Ghost.EnsureManifest(true);
	Pump();
	ASSERT_EQ(m_Http.m_vRequests.size(), AfterGet + 1);
	auto pHead = m_Http.FindLast("watchable.jsonl");
	ASSERT_NE(pHead, nullptr);
	EXPECT_EQ(pHead->Kind(), RANK_GHOST_TEST_REQUEST_HEAD);
	pHead->Complete({}, 200, EHttpState::DONE, 123);
	Pump();
	EXPECT_EQ(m_Http.m_vRequests.size(), AfterGet + 1);
	EXPECT_EQ(m_Ghost.ManifestState(), CRankGhost::EManifestState::READY);

	// 服务端不支持 HEAD 时回退到 GET，正文重新解析。
	m_Ghost.EnsureManifest(true);
	Pump();
	pHead = m_Http.FindLast("watchable.jsonl");
	ASSERT_NE(pHead, nullptr);
	ASSERT_EQ(pHead->Kind(), RANK_GHOST_TEST_REQUEST_HEAD);
	pHead->Complete({}, 405);
	Pump();
	ASSERT_EQ(m_Http.m_vRequests.size(), AfterGet + 3);
	EXPECT_EQ(m_Http.FindLast("watchable.jsonl")->Kind(), RANK_GHOST_TEST_REQUEST_GET_BOTH);
	CompleteManifest();
	Pump();
	EXPECT_EQ(m_Ghost.ManifestState(), CRankGhost::EManifestState::READY);
}

TEST_F(CRankGhostStateTest, ManifestDiskCacheYieldsReadyImmediatelyAndHeadReusesIt)
{
	ASSERT_TRUE(qm_storage::EnsureFolder(m_pStorage.get(), qm_storage::CACHE_REMOTE_DIR));
	const std::string Body = ManifestBody();
	WriteFile(qm_storage::WATCHABLE_MANIFEST_CACHE_FILE, Body);
	const SHA256_DIGEST Sha = sha256(Body.data(), Body.size());
	char aMeta[160];
	ASSERT_TRUE(qmclient::rank_demo::FormatManifestMeta(123, Sha, aMeta, sizeof(aMeta)));
	WriteFile(qm_storage::WATCHABLE_MANIFEST_META_FILE, aMeta);

	m_Ghost.EnsureManifest();
	Pump();
	ASSERT_EQ(m_Ghost.ManifestState(), CRankGhost::EManifestState::READY);
	ASSERT_EQ(m_Ghost.CollectRankEntries("Test Map", 1).size(), 1U);
	EXPECT_TRUE(m_Http.m_vRequests.empty());

	m_Ghost.EnsureManifest(true);
	Pump();
	ASSERT_EQ(m_Http.m_vRequests.size(), 1U);
	auto pHead = m_Http.FindLast("watchable.jsonl");
	ASSERT_NE(pHead, nullptr);
	EXPECT_EQ(pHead->Kind(), RANK_GHOST_TEST_REQUEST_HEAD);
	pHead->Complete({}, 200, EHttpState::DONE, 123);
	Pump();
	EXPECT_EQ(m_Http.m_vRequests.size(), 1U);
	EXPECT_EQ(m_Ghost.ManifestState(), CRankGhost::EManifestState::READY);
}

TEST_F(CRankGhostStateTest, ManifestFailureStaysFailedUntilForcedRetry)
{
	StartManifestLookup();
	CompleteManifest("", 500);
	Pump();
	EXPECT_EQ(m_Ghost.ManifestState(), CRankGhost::EManifestState::FAILED);
	const size_t Requests = m_Http.m_vRequests.size();
	m_Ghost.EnsureManifest();
	Pump();
	EXPECT_EQ(m_Http.m_vRequests.size(), Requests);
	m_Ghost.EnsureManifest(true);
	Pump();
	EXPECT_EQ(m_Http.m_vRequests.size(), Requests + 1);
	CompleteManifest();
	Pump();
	EXPECT_EQ(m_Ghost.ManifestState(), CRankGhost::EManifestState::READY);
}

TEST_F(CRankGhostStateTest, DownloadQueueStartsFourConcurrentTasksAndKeepsFifthQueued)
{
	StartManifestLookup();
	CompleteManifest(MultiManifestBody());
	Pump();
	ASSERT_EQ(m_Ghost.ManifestState(), CRankGhost::EManifestState::READY);
	for(int i = 0; i < 5; ++i)
	{
		std::string Demo = "x" + std::to_string(i) + ".demo.gz";
		m_Ghost.RequestDemoDownload(Demo.c_str());
	}
	Pump();
	const auto CountDemoRequests = [&](const char *pNeedle) {
		return std::count_if(m_Http.m_vRequests.begin(), m_Http.m_vRequests.end(), [&](const auto &pRequest) {
			return str_find(pRequest->Url(), pNeedle) != nullptr;
		});
	};
	EXPECT_EQ(CountDemoRequests("/demos/x0.demo.gz"), 1);
	EXPECT_EQ(CountDemoRequests("/demos/x3.demo.gz"), 1);
	EXPECT_EQ(CountDemoRequests("/demos/x4.demo.gz"), 0);
	EXPECT_EQ(m_Ghost.IsDemoDownloadQueued("x4.demo.gz"), true);
	EXPECT_TRUE(m_Ghost.HasDemoDownload());
}

TEST_F(CRankGhostStateTest, FullVerifiedDemoFlowBuildsGhostAndPublishesSlot)
{
	const std::string Demo = CreateDemo();
	StartManifestLookup();
	CompleteManifest();
	Pump();
	auto pDemoRequest = m_Http.Find("/demos/");
	ASSERT_NE(pDemoRequest, nullptr);
	pDemoRequest->Complete(Demo);
	Pump();
	// 解析和写盘阶段推进。
	for(int i = 0; i < 6 && !m_Ghost.IsGhostLoaded(); ++i)
		Pump();
	EXPECT_EQ(m_Ghost.IsGhostLoaded(), true);
	EXPECT_EQ(m_Ghost.LoadedGhostCount(), 1);
	EXPECT_EQ(m_Ghost.IsBusy(), false);
	EXPECT_EQ(m_PublishedSlots, 1);
	EXPECT_FALSE(m_vEchoes.empty());
}

TEST_F(CRankGhostStateTest, DownloadCancelAbortsActiveRequestAndRemovesCandidate)
{
	StartManifestLookup();
	CompleteManifest(MultiManifestBody());
	Pump();
	m_Ghost.RequestDemoDownload("x0.demo.gz");
	Pump();
	EXPECT_EQ(m_Ghost.HasDemoDownload(), true);
	m_Ghost.OnShutdown();
	EXPECT_EQ(m_Ghost.HasDemoDownload(), false);
	EXPECT_EQ(m_Ghost.IsDemoDownloadQueued("x0.demo.gz"), false);
	auto pDemo = m_Http.Find("/demos/x0.demo.gz");
	ASSERT_NE(pDemo, nullptr);
	EXPECT_TRUE(pDemo->Aborted() || pDemo->Done());
}

TEST_F(CRankGhostStateTest, DownloadQueueDrainsAllFiveAndCachesEveryDemo)
{
	const std::string Demo = CreateDemo();
	StartManifestLookup();
	CompleteManifest(MultiManifestBody());
	Pump();
	for(int i = 0; i < 5; ++i)
	{
		std::string Name = "x" + std::to_string(i) + ".demo.gz";
		m_Ghost.RequestDemoDownload(Name.c_str());
	}
	Pump();
	for(int Iter = 0; Iter < 20 && m_Ghost.HasDemoDownload(); ++Iter)
	{
		bool Completed = false;
		for(int i = 0; i < 5; ++i)
		{
			std::string Name = "x" + std::to_string(i) + ".demo.gz";
			auto pRequest = FindDemo(Name.c_str());
			if(pRequest != nullptr && pRequest->State() == EHttpState::RUNNING)
			{
				pRequest->Complete(Demo);
				Completed = true;
				break;
			}
		}
		ASSERT_TRUE(Completed);
		Pump();
	}
	EXPECT_FALSE(m_Ghost.HasDemoDownload());
	for(int i = 0; i < 5; ++i)
	{
		std::string Name = "x" + std::to_string(i) + ".demo.gz";
		EXPECT_TRUE(DemoCached(Name.c_str())) << Name;
	}
}

TEST_F(CRankGhostStateTest, DownloadFailureRemovesCandidateAndRetrySucceeds)
{
	const std::string Demo = CreateDemo();
	StartManifestLookup();
	CompleteManifest(MultiManifestBody());
	Pump();
	m_Ghost.RequestDemoDownload("x0.demo.gz");
	Pump();
	auto pFirst = FindDemo("x0.demo.gz");
	ASSERT_NE(pFirst, nullptr);
	const std::string Tmp = pFirst->TemporaryPath();
	pFirst->Complete({}, 500);
	Pump();
	EXPECT_FALSE(m_Ghost.HasDemoDownload());
	EXPECT_FALSE(DemoCached("x0.demo.gz"));
	EXPECT_FALSE(m_pStorage->FileExists(Tmp.c_str(), IStorage::TYPE_SAVE_OR_ABSOLUTE));

	m_Ghost.RequestDemoDownload("x0.demo.gz");
	Pump();
	auto pRetry = FindDemo("x0.demo.gz");
	ASSERT_NE(pRetry, nullptr);
	EXPECT_NE(pRetry, pFirst);
	pRetry->Complete(Demo);
	Pump();
	EXPECT_FALSE(m_Ghost.HasDemoDownload());
	EXPECT_TRUE(DemoCached("x0.demo.gz"));
}

TEST_F(CRankGhostStateTest, DownloadValidationFailureRemovesCandidateAndRetrySucceeds)
{
	const std::string Demo = CreateDemo();
	StartManifestLookup();
	CompleteManifest(MultiManifestBody());
	Pump();
	m_Ghost.RequestDemoDownload("x0.demo.gz");
	Pump();
	auto pFirst = FindDemo("x0.demo.gz");
	ASSERT_NE(pFirst, nullptr);
	pFirst->Complete("not-a-demo");
	Pump();
	EXPECT_FALSE(m_Ghost.HasDemoDownload());
	EXPECT_FALSE(DemoCached("x0.demo.gz"));

	m_Ghost.RequestDemoDownload("x0.demo.gz");
	Pump();
	auto pRetry = FindDemo("x0.demo.gz");
	ASSERT_NE(pRetry, nullptr);
	EXPECT_NE(pRetry, pFirst);
	pRetry->Complete(Demo);
	Pump();
	EXPECT_TRUE(DemoCached("x0.demo.gz"));
}

TEST_F(CRankGhostStateTest, DownloadCancelAbortsValidatingJobAndRemovesCandidate)
{
	const std::string Demo = CreateDemo();
	StartManifestLookup();
	CompleteManifest(MultiManifestBody());
	Pump();
	m_Ghost.RequestDemoDownload("x0.demo.gz");
	Pump();
	auto pRequest = FindDemo("x0.demo.gz");
	ASSERT_NE(pRequest, nullptr);
	const std::string Candidate = pRequest->Dest();
	pRequest->Complete(Demo);
	m_Ghost.OnUpdate();
	EXPECT_TRUE(m_Ghost.HasDemoDownload());
	EXPECT_TRUE(m_pStorage->FileExists(Candidate.c_str(), IStorage::TYPE_SAVE));
	m_Ghost.OnShutdown();
	EXPECT_FALSE(m_Ghost.HasDemoDownload());
	EXPECT_FALSE(m_pStorage->FileExists(Candidate.c_str(), IStorage::TYPE_SAVE));
	m_Engine.RunJobs();
}

TEST_F(CRankGhostStateTest, RankGhostRetriesAfterInvalidDemoAndCompletes)
{
	const std::string Demo = CreateDemo();
	StartManifestLookup();
	CompleteManifest();
	Pump();
	auto pFirst = FindDemo("test-demo-v1.demo.gz");
	ASSERT_NE(pFirst, nullptr);
	pFirst->Complete("not-a-demo");
	Pump();
	EXPECT_FALSE(m_Ghost.IsGhostLoaded());
	EXPECT_FALSE(m_Ghost.IsBusy());
	EXPECT_EQ(m_Ghost.LoadedGhostCount(), 0);
	EXPECT_FALSE(DemoCached("test-demo-v1.demo.gz"));
	bool SawInvalid = false;
	for(const auto &Echo : m_vEchoes)
		if(Echo.find("not a valid demo") != std::string::npos)
			SawInvalid = true;
	EXPECT_TRUE(SawInvalid);

	m_Ghost.RequestCurrentMapGhost(1);
	Pump();
	auto pRetry = FindDemo("test-demo-v1.demo.gz");
	ASSERT_NE(pRetry, nullptr);
	EXPECT_NE(pRetry, pFirst);
	pRetry->Complete(Demo);
	PumpUntilGhostLoaded();
	EXPECT_EQ(m_Ghost.IsGhostLoaded(), true);
	EXPECT_EQ(m_Ghost.LoadedGhostCount(), 1);
	EXPECT_EQ(m_PublishedSlots, 1);
}

TEST_F(CRankGhostStateTest, RankGhostUnloadsAndReloadsFromCachedGhost)
{
	const std::string Demo = CreateDemo();
	StartManifestLookup();
	CompleteManifest();
	Pump();
	auto pDemo = FindDemo("test-demo-v1.demo.gz");
	ASSERT_NE(pDemo, nullptr);
	pDemo->Complete(Demo);
	PumpUntilGhostLoaded();
	ASSERT_EQ(m_Ghost.IsGhostLoaded(), true);
	const int Published = m_PublishedSlots;

	m_Ghost.RequestGhostOff();
	Pump();
	EXPECT_FALSE(m_Ghost.IsGhostLoaded());
	EXPECT_EQ(m_Ghost.LoadedGhostCount(), 0);
	const size_t RequestsBeforeReload = m_Http.m_vRequests.size();
	m_Ghost.RequestCurrentMapGhost(1);
	PumpUntilGhostLoaded();
	PumpUntilIdle();
	EXPECT_EQ(m_Ghost.IsGhostLoaded(), true);
	EXPECT_EQ(m_Ghost.LoadedGhostCount(), 1);
	EXPECT_GT(m_PublishedSlots, Published);
	EXPECT_EQ(m_Http.m_vRequests.size(), RequestsBeforeReload);
}

TEST_F(CRankGhostStateTest, ShutdownDuringParseLoadDoesNotPublishGhost)
{
	const std::string Demo = CreateDemo();
	StartManifestLookup();
	CompleteManifest();
	Pump();
	auto pDemo = FindDemo("test-demo-v1.demo.gz");
	ASSERT_NE(pDemo, nullptr);
	pDemo->Complete(Demo);
	m_Ghost.OnUpdate(); // 完成下载提交并排队后台校验
	m_Engine.RunJobs(); // 校验通过
	m_Ghost.OnUpdate(); // 启动后台解析加载
	EXPECT_TRUE(m_Ghost.IsBusy());
	m_Ghost.OnShutdown();
	m_Engine.RunJobs();
	m_Ghost.OnUpdate();
	EXPECT_FALSE(m_Ghost.IsGhostLoaded());
	EXPECT_EQ(m_Ghost.LoadedGhostCount(), 0);
	EXPECT_EQ(m_PublishedSlots, 0);
	EXPECT_FALSE(m_Ghost.IsBusy());
}
