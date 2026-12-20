#include <base/fs.h>

#include <engine/shared/json.h>
#include <engine/storage.h>

#include <game/client/components/qmclient/qm_local_state_file.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <thread>

namespace
{
	class CQmLocalStateFileWriterTest : public ::testing::Test
	{
	protected:
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;
		std::string m_Path;

		void SetUp() override
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			const std::string Resolved = qm_local_state_file::ResolveConfiguredPath(m_pStorage.get(), "qmclient/local_state.json");
			ASSERT_FALSE(Resolved.empty());
			m_Path = Resolved;
		}

		bool TryRead(const std::string &Path, std::string &Out) const
		{
			void *pData = nullptr;
			unsigned Size = 0;
			if(!m_pStorage->ReadFile(Path.c_str(), IStorage::TYPE_ABSOLUTE, &pData, &Size))
				return false;
			const std::unique_ptr<void, decltype(&free)> Owner(pData, free);
			Out = pData != nullptr ? std::string(static_cast<const char *>(pData), Size) : std::string();
			return true;
		}

		bool WaitForContent(const std::function<bool(const std::string &)> &Predicate, std::string *pLast = nullptr) const
		{
			const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
			std::string Data;
			while(std::chrono::steady_clock::now() < Deadline)
			{
				if(TryRead(m_Path, Data) && Predicate(Data))
				{
					if(pLast != nullptr)
						*pLast = Data;
					return true;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			if(pLast != nullptr)
				*pLast = Data;
			return false;
		}
	};

	bool IsOnline(const std::string &Data, bool Expected)
	{
		std::unique_ptr<json_value, decltype(&json_value_free)> Root(json_parse(Data.c_str(), Data.size()), json_value_free);
		if(Root == nullptr)
			return false;
		const json_value *pOnline = json_object_get(Root.get(), "online");
		return pOnline != nullptr && json_boolean_get(pOnline) == (Expected ? 1 : 0);
	}

	bool IsFrozen(const std::string &Data, bool Expected)
	{
		std::unique_ptr<json_value, decltype(&json_value_free)> Root(json_parse(Data.c_str(), Data.size()), json_value_free);
		if(Root == nullptr)
			return false;
		const json_value *pMain = json_object_get(Root.get(), "main");
		if(pMain == nullptr)
			return false;
		const json_value *pFrozen = json_object_get(pMain, "frozen");
		return pFrozen != nullptr && json_boolean_get(pFrozen) == (Expected ? 1 : 0);
	}

	int64_t ParseTime(const std::string &Data)
	{
		std::unique_ptr<json_value, decltype(&json_value_free)> Root(json_parse(Data.c_str(), Data.size()), json_value_free);
		if(Root == nullptr)
			return -1;
		const json_value *pTime = json_object_get(Root.get(), "time");
		return pTime != nullptr && pTime->type == json_integer ? static_cast<int64_t>(pTime->u.integer) : -1;
	}
} // namespace

TEST_F(CQmLocalStateFileWriterTest, DisabledPathDoesNotCreateFile)
{
	CQmLocalStateFileWriter Writer;
	EXPECT_FALSE(Writer.HasOutputPath());

	SQmLocalStateSnapshot State;
	State.m_Online = true;
	Writer.Update(m_pStorage.get(), "", State, 0, 1000, false);
	std::this_thread::sleep_for(std::chrono::milliseconds(30));
	EXPECT_FALSE(fs_is_file(m_Path.c_str()));
	Writer.FlushAndStop();
}

TEST_F(CQmLocalStateFileWriterTest, WritesStateChangesAndFinalOfflineState)
{
	CQmLocalStateFileWriter Writer;
	SQmLocalStateSnapshot State;
	State.m_Online = true;
	State.m_DummyConnected = true;
	State.m_Active = 0;
	State.m_Main = {true, true, false, 512340, false};
	State.m_Dummy = {true, false, false, 0, true};

	Writer.Update(m_pStorage.get(), "qmclient/local_state.json", State, 0, 1000, false);
	ASSERT_TRUE(Writer.HasOutputPath());
	ASSERT_TRUE(WaitForContent([](const std::string &Data) { return IsOnline(Data, true) && IsFrozen(Data, true); }));

	State.m_Main = {true, false, false, 0, false};
	Writer.Update(m_pStorage.get(), "qmclient/local_state.json", State, 1, 1000, false);
	ASSERT_TRUE(WaitForContent([](const std::string &Data) { return IsOnline(Data, true) && IsFrozen(Data, false); }));

	Writer.Update(m_pStorage.get(), "qmclient/local_state.json", SQmLocalStateSnapshot{}, 2, 1000, true);
	Writer.FlushAndStop();

	std::string Final;
	ASSERT_TRUE(WaitForContent([](const std::string &Data) { return IsOnline(Data, false); }, &Final));
	EXPECT_TRUE(IsFrozen(Final, false));
}

TEST_F(CQmLocalStateFileWriterTest, HeartbeatRewritesUnchangedState)
{
	CQmLocalStateFileWriter Writer;
	SQmLocalStateSnapshot State;
	State.m_Online = true;
	State.m_Main = {true, false, false, 0, false};

	Writer.Update(m_pStorage.get(), "qmclient/local_state.json", State, 0, 1000, false);
	std::string Initial;
	ASSERT_TRUE(WaitForContent([](const std::string &Data) { return IsOnline(Data, true); }, &Initial));
	const int64_t InitialTime = ParseTime(Initial);
	ASSERT_GT(InitialTime, 0);

	std::this_thread::sleep_for(std::chrono::milliseconds(10));
	Writer.Update(m_pStorage.get(), "qmclient/local_state.json", State, 1000, 1000, false);
	ASSERT_TRUE(WaitForContent([InitialTime](const std::string &Data) {
		const int64_t Time = ParseTime(Data);
		return Time > InitialTime;
	}));
	Writer.FlushAndStop();
}

TEST_F(CQmLocalStateFileWriterTest, ConcurrentReadsOnlySeeCompleteJson)
{
	CQmLocalStateFileWriter Writer;
	SQmLocalStateSnapshot State;
	State.m_Online = true;
	State.m_Main = {true, false, false, 0, false};
	Writer.Update(m_pStorage.get(), "qmclient/local_state.json", State, 0, 1000, false);
	ASSERT_TRUE(WaitForContent([](const std::string &Data) { return IsOnline(Data, true); }));

	std::atomic<bool> Stop{false};
	std::atomic<int> Reads{0};
	std::atomic<int> Failures{0};
	std::thread Reader([this, &Stop, &Reads, &Failures] {
		while(!Stop.load())
		{
			std::string Data;
			if(!TryRead(m_Path, Data))
			{
				Failures.fetch_add(1);
				continue;
			}
			std::unique_ptr<json_value, decltype(&json_value_free)> Root(json_parse(Data.c_str(), Data.size()), json_value_free);
			if(Root == nullptr || json_object_get(Root.get(), "online") == nullptr ||
				json_object_get(Root.get(), "main") == nullptr || json_object_get(Root.get(), "dummy") == nullptr)
				Failures.fetch_add(1);
			Reads.fetch_add(1);
		}
	});

	for(int i = 0; i < 60; ++i)
	{
		State.m_Main.m_Frozen = (i % 2) == 0;
		State.m_Main.m_FreezeEnd = State.m_Main.m_Frozen ? i + 1 : 0;
		Writer.Update(m_pStorage.get(), "qmclient/local_state.json", State, i + 1, 1000, false);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	Stop.store(true);
	Reader.join();
	Writer.FlushAndStop();

	EXPECT_EQ(Failures.load(), 0);
	EXPECT_GT(Reads.load(), 0);
}
