#include "qm_local_state_file.h"

#include <base/fs.h>
#include <base/io.h>
#include <base/log.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/storage.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <limits>
#include <mutex>
#include <thread>
#include <utility>

namespace
{
	constexpr size_t CONFIG_PATH_BUFFER_SIZE = 1024;
	constexpr int64_t RETRY_DELAY_MS = 200;
	constexpr int64_t MAX_RETRY_DELAY_MS = 1000;
	// pid + 后缀预留，避免 FormatTmpPath 截断后覆盖另一个文件。
	constexpr size_t TEMP_PATH_RESERVE = 32;

	int64_t CurrentUnixMillis()
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::system_clock::now().time_since_epoch())
			.count();
	}

	const char *BoolStr(bool Value)
	{
		return Value ? "true" : "false";
	}

	bool HasParentSegment(const std::string &Path)
	{
		return Path == ".." || str_startswith(Path.c_str(), "../") ||
		       str_find(Path.c_str(), "/../") != nullptr || str_endswith(Path.c_str(), "/..") != nullptr;
	}
} // namespace

std::string qm_local_state_file::ResolveConfiguredPath(IStorage *pStorage, const char *pConfiguredPath)
{
	if(pStorage == nullptr || pConfiguredPath == nullptr || pConfiguredPath[0] == '\0')
		return {};

	std::string Path = pConfiguredPath;
	std::replace(Path.begin(), Path.end(), '\\', '/');
	if(Path.empty() || Path.back() == '/' || Path.size() + TEMP_PATH_RESERVE >= IO_MAX_PATH_LENGTH)
		return {};

	if(fs_is_relative_path(Path.c_str()))
	{
		// 相对路径锚定配置目录，禁止越过该目录。
		if(Path == "." || HasParentSegment(Path))
			return {};
		char aRoot[IO_MAX_PATH_LENGTH];
		pStorage->GetCompletePath(IStorage::TYPE_SAVE, "", aRoot, sizeof(aRoot));
		if(aRoot[0] == '\0')
			return {};
		std::string Root = aRoot;
		std::replace(Root.begin(), Root.end(), '\\', '/');
		while(Root.size() > 1 && Root.back() == '/')
			Root.pop_back();
		if(Root.size() + 1 + Path.size() + TEMP_PATH_RESERVE >= IO_MAX_PATH_LENGTH)
			return {};
		Path = Root + "/" + Path;
	}

	return Path.size() + TEMP_PATH_RESERVE < IO_MAX_PATH_LENGTH ? Path : std::string();
}

std::string qm_local_state_file::Serialize(const SQmLocalStateSnapshot &State, int64_t UnixMillis)
{
	char aBuf[512];
	str_format(aBuf, sizeof(aBuf),
		"{\n"
		"  \"schema\": %d,\n"
		"  \"time\": %lld,\n"
		"  \"online\": %s,\n"
		"  \"dummy_connected\": %s,\n"
		"  \"active\": %d,\n"
		"  \"main\": { \"alive\": %s, \"frozen\": %s, \"deep_frozen\": %s, \"freeze_end\": %d, \"spec\": %s },\n"
		"  \"dummy\": { \"alive\": %s, \"frozen\": %s, \"deep_frozen\": %s, \"freeze_end\": %d, \"spec\": %s }\n"
		"}\n",
		SCHEMA_VERSION,
		static_cast<long long>(UnixMillis),
		BoolStr(State.m_Online),
		BoolStr(State.m_DummyConnected),
		State.m_Active,
		BoolStr(State.m_Main.m_Alive), BoolStr(State.m_Main.m_Frozen), BoolStr(State.m_Main.m_DeepFrozen), State.m_Main.m_FreezeEnd, BoolStr(State.m_Main.m_Spec),
		BoolStr(State.m_Dummy.m_Alive), BoolStr(State.m_Dummy.m_Frozen), BoolStr(State.m_Dummy.m_DeepFrozen), State.m_Dummy.m_FreezeEnd, BoolStr(State.m_Dummy.m_Spec));
	return std::string(aBuf);
}

bool qm_local_state_file::WriteAtomic(const char *pFullPath, const std::string &Content)
{
	if(pFullPath == nullptr || pFullPath[0] == '\0')
		return false;
	const size_t PathLength = str_length(pFullPath);
	if(PathLength + TEMP_PATH_RESERVE >= IO_MAX_PATH_LENGTH || Content.size() > std::numeric_limits<unsigned>::max())
		return false;

	char aTemporary[IO_MAX_PATH_LENGTH];
	IStorage::FormatTmpPath(aTemporary, sizeof(aTemporary), pFullPath);
	if(fs_makedir_rec_for(pFullPath) != 0)
		return false;

	IOHANDLE File = io_open(aTemporary, IOFLAG_WRITE);
	if(File == nullptr)
		return false;
	const unsigned Size = static_cast<unsigned>(Content.size());
	const bool Written = io_write(File, Content.data(), Size) == Size;
	const int Error = io_error(File);
	const int Closed = io_close(File);
	if(!Written || Error != 0 || Closed != 0)
	{
		fs_remove(aTemporary);
		return false;
	}
	if(fs_rename(aTemporary, pFullPath, false) != 0)
	{
		fs_remove(aTemporary);
		return false;
	}
	return true;
}

struct CQmLocalStateFileWriter::SImpl
{
	struct SPending
	{
		SQmLocalStateSnapshot m_State;
		bool m_Has = false;
	};

	std::mutex m_Mutex;
	std::condition_variable m_Cv;
	std::thread m_Thread;
	bool m_bStop = false;
	SPending m_Pending;
	// 仅路径变化时由主线程更新，写线程取任务时复制，心跳不复制路径。
	std::string m_PublishedPath;

	// 以下字段仅主线程访问。
	char m_aConfiguredPath[CONFIG_PATH_BUFFER_SIZE] = {};
	std::string m_ResolvedPath;
	SQmLocalStateSnapshot m_LastQueuedState;
	int64_t m_LastQueuedTicks = 0;
	bool m_bStartFailed = false;

	bool StartThread()
	{
		if(m_Thread.joinable())
			return true;
		if(m_bStartFailed)
			return false;
		try
		{
			m_Thread = std::thread([this] { WorkerMain(); });
			return true;
		}
		catch(const std::exception &Error)
		{
			m_bStartFailed = true;
			log_error("qm_local_state_file", "Failed to start writer thread: %s", Error.what());
		}
		catch(...)
		{
			m_bStartFailed = true;
			log_error("qm_local_state_file", "Failed to start writer thread");
		}
		return false;
	}

	void WorkerMain()
	{
		SQmLocalStateSnapshot JobState;
		std::string JobPath;
		bool HasJob = false;
		int64_t RetryDelayMs = RETRY_DELAY_MS;
		for(;;)
		{
			{
				std::unique_lock<std::mutex> Lock(m_Mutex);
				for(;;)
				{
					if(m_Pending.m_Has)
					{
						JobState = m_Pending.m_State;
						JobPath = m_PublishedPath;
						m_Pending.m_State = SQmLocalStateSnapshot{};
						m_Pending.m_Has = false;
						HasJob = true;
						RetryDelayMs = RETRY_DELAY_MS;
						break;
					}
					if(m_bStop)
						return;
					if(HasJob)
						break;
					m_Cv.wait(Lock);
				}
			}

			if(!HasJob)
				continue;
			if(JobPath.empty())
			{
				HasJob = false;
				continue;
			}

			const std::string Content = qm_local_state_file::Serialize(JobState, CurrentUnixMillis());
			if(qm_local_state_file::WriteAtomic(JobPath.c_str(), Content))
			{
				HasJob = false;
				RetryDelayMs = RETRY_DELAY_MS;
				continue;
			}

			// 文件被读取方短暂占用或目录不可写：保留最新状态退避重试，不阻塞主线程。
			std::unique_lock<std::mutex> Lock(m_Mutex);
			if(!m_Pending.m_Has && !m_bStop)
				m_Cv.wait_for(Lock, std::chrono::milliseconds(RetryDelayMs), [this] { return m_Pending.m_Has || m_bStop; });
			RetryDelayMs = std::min(RetryDelayMs * 2, MAX_RETRY_DELAY_MS);
		}
	}
};

CQmLocalStateFileWriter::CQmLocalStateFileWriter() : m_pImpl(std::make_unique<SImpl>())
{
}

CQmLocalStateFileWriter::~CQmLocalStateFileWriter()
{
	FlushAndStop();
}

void CQmLocalStateFileWriter::Update(IStorage *pStorage, const char *pConfiguredPath, const SQmLocalStateSnapshot &State, int64_t NowTicks, int64_t HeartbeatTicks, bool Force)
{
	SImpl &Impl = *m_pImpl;
	const char *pPath = pConfiguredPath != nullptr ? pConfiguredPath : "";
	const bool PathChanged = str_comp(pPath, Impl.m_aConfiguredPath) != 0;
	if(PathChanged)
	{
		str_copy(Impl.m_aConfiguredPath, pPath, sizeof(Impl.m_aConfiguredPath));
		Impl.m_ResolvedPath = qm_local_state_file::ResolveConfiguredPath(pStorage, pPath);
		Impl.m_bStartFailed = false;
		m_HasOutputPath = !Impl.m_ResolvedPath.empty();
		if(pPath[0] != '\0' && Impl.m_ResolvedPath.empty())
			log_error("qm_local_state_file", "Invalid local state file path: '%s'", pPath);
		{
			std::lock_guard<std::mutex> Lock(Impl.m_Mutex);
			Impl.m_PublishedPath = m_HasOutputPath ? Impl.m_ResolvedPath : std::string();
		}
		Force = true;
	}

	if(!m_HasOutputPath || Impl.m_bStop)
		return;

	const bool StateChanged = !(State == Impl.m_LastQueuedState);
	const bool HeartbeatDue = HeartbeatTicks > 0 && NowTicks - Impl.m_LastQueuedTicks >= HeartbeatTicks;
	if(!Force && !StateChanged && !HeartbeatDue)
		return;

	if(!Impl.StartThread())
		return;

	{
		std::lock_guard<std::mutex> Lock(Impl.m_Mutex);
		Impl.m_Pending.m_State = State;
		Impl.m_Pending.m_Has = true;
	}
	Impl.m_LastQueuedState = State;
	Impl.m_LastQueuedTicks = NowTicks;
	Impl.m_Cv.notify_one();
}

void CQmLocalStateFileWriter::FlushAndStop()
{
	SImpl &Impl = *m_pImpl;
	{
		std::lock_guard<std::mutex> Lock(Impl.m_Mutex);
		Impl.m_bStop = true;
	}
	Impl.m_Cv.notify_all();
	if(Impl.m_Thread.joinable())
		Impl.m_Thread.join();
}
