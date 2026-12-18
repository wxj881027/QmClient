#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_RACE_DEMO_STORAGE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_RACE_DEMO_STORAGE_H

#include "media_paths.h"

#include <base/fs.h>
#include <base/fs_path.h>

#include <engine/engine.h>
#include <engine/shared/jobs.h>

#include <game/client/race.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace qm_race_demo
{
	// 任务只持有已关闭的临时文件路径，不借用客户端、存储对象或录像器。
	class CExpiredRemovalJob final : public IJob
	{
		const std::string m_Path;
		std::once_flag m_Once;
		bool m_Removed = false;

		void Run() override { Finish(); }

	public:
		explicit CExpiredRemovalJob(std::string Path) :
			m_Path(std::move(Path)) {}

		bool Finish()
		{
			// 重进同图和退出可以接手还没调度的任务。队列稍后执行时不能再删除同名新录像。
			std::call_once(m_Once, [this] {
				try
				{
					m_Removed = fs_remove(m_Path.c_str()) == 0;
				}
				catch(...)
				{
					// 由主线程沿用原来的失败提示和重试间隔。
					m_Removed = false;
				}
			});
			return m_Removed;
		}
	};

	class CStorageOperations
	{
		IStorage &m_Storage;

		std::string PhysicalPath(const char *pPath, int Type)
		{
			if(Type == IStorage::TYPE_ABSOLUTE)
				return str_length(pPath) < IO_MAX_PATH_LENGTH ? pPath : "";
			char aRoot[IO_MAX_PATH_LENGTH];
			m_Storage.GetCompletePath(Type, "", aRoot, sizeof(aRoot));
			return qmclient::media_paths::Join(aRoot[0] ? aRoot : ".", pPath);
		}

		bool Exists(const char *pPath, int Type, bool &Present)
		{
			const std::string Physical = PhysicalPath(pPath, Type);
			if(Physical.empty())
				return false;
			std::error_code Error;
			const auto Status = std::filesystem::symlink_status(fs_path_from_utf8(Physical), Error);
			if(Error && Error != std::errc::no_such_file_or_directory)
				return false;
			Present = std::filesystem::exists(Status);
			return true;
		}

	public:
		explicit CStorageOperations(IStorage &Storage) :
			m_Storage(Storage) {}

		template<typename TVisitor>
		bool Enumerate(const char *pDirectory, int Type, const TVisitor &Visitor)
		{
			const std::string Physical = PhysicalPath(pDirectory, Type);
			if(Physical.empty())
				return false;
			std::error_code Error;
			std::filesystem::directory_iterator Iterator(fs_path_from_utf8(Physical), Error), End;
			if(Error)
				return false;
			while(Iterator != End)
			{
				const bool IsDirectory = Iterator->is_directory(Error);
				if(Error)
					return false;
				const auto Utf8Name = Iterator->path().filename().u8string();
				const std::string Name(reinterpret_cast<const char *>(Utf8Name.data()), Utf8Name.size());
				if(str_utf8_check(Name.c_str()) && !Visitor(Name.c_str(), IsDirectory))
					return false;
				Iterator.increment(Error);
				if(Error)
					return false;
			}
			return true;
		}

		bool DestinationAvailable(const char *pPath, int Type)
		{
			bool Present;
			return Exists(pPath, Type, Present) && !Present;
		}

		bool Rename(const char *pSource, const char *pDestination, int Type)
		{
			if(PhysicalPath(pSource, Type).empty() || PhysicalPath(pDestination, Type).empty())
				return false;
			// 禁止 Windows 在重命名失败后删除目标再重试。
			return m_Storage.RenameFile(pSource, pDestination, Type, false);
		}

		std::shared_ptr<CExpiredRemovalJob> PrepareExpiredRemoval(const char *pPath, int Type)
		{
			// 与存储层的解析结果逐字节核对。相对路径、超长或不一致时保留同步删除。
			std::string Path = PhysicalPath(pPath, Type);
			if(Path.empty() || fs_is_relative_path(Path.c_str()))
				return nullptr;
			char aFullPath[IO_MAX_PATH_LENGTH];
			m_Storage.GetCompletePath(Type, pPath, aFullPath, sizeof(aFullPath));
			if(Path != aFullPath)
				return nullptr;
			return std::make_shared<CExpiredRemovalJob>(std::move(Path));
		}

		bool Remove(const char *pPath, int Type)
		{
			if(PhysicalPath(pPath, Type).empty())
				return false;
			if(m_Storage.RemoveFile(pPath, Type))
				return true;
			bool Present;
			return Exists(pPath, Type, Present) && !Present;
		}
	};

	class CFinalizer
	{
		struct CRequest
		{
			char m_aSource[IO_MAX_PATH_LENGTH] = "";
			char m_aMap[IO_MAX_PATH_LENGTH] = "";
			char m_aPlayer[IO_MAX_PATH_LENGTH] = "";
			int m_Time = -1;
			bool m_WithPlayer = false;
		};

		CRequest m_Request;
		std::shared_ptr<CExpiredRemovalJob> m_pExpiredRemoval;
		bool m_Pending = false;
		bool m_Busy = false;
		bool m_ReportedFailure = false;
		bool m_InvalidRecording = false;
		std::chrono::nanoseconds m_NextAttempt{0};

		template<typename TNotify>
		void ReportOnce(const TNotify &Notify, bool AfterCommit) noexcept
		{
			if(m_ReportedFailure)
				return;
			m_ReportedFailure = true;
			try
			{
				Notify(AfterCommit);
			}
			catch(...)
			{
			}
		}

	public:
		struct CStopResult
		{
			bool m_Stopped;
			bool m_ValidRecording;
		};

		enum class EAttempt
		{
			NORMAL,
			EXPIRED_PREPARATION,
			BEFORE_CAPTURE,
			SHUTDOWN,
		};

		enum class EOutcome
		{
			IDLE,
			DEFERRED,
			RETRY,
			SAVED,
			DISCARDED,
			SAVED_CLEANUP_FAILED,
			DISCARDED_CLEANUP_FAILED,
		};

		bool Pending() const { return m_Pending; }
		bool RemovingExpiredPreparation() const { return m_pExpiredRemoval && !m_Busy; }
		bool CanStartCapture() const { return !m_Pending && !m_Busy; }

		// 首次停止时固定文件与命名上下文；复位或后续失败不能改写待处理录像。
		bool Queue(const char *pSource, const char *pMap, const char *pPlayer, bool WithPlayer, int Time) noexcept
		{
			if(!CanStartCapture() || pSource[0] == '\0' || str_length(pSource) >= IO_MAX_PATH_LENGTH ||
				str_length(pMap) >= IO_MAX_PATH_LENGTH || str_length(pPlayer) >= IO_MAX_PATH_LENGTH ||
				str_find(pMap, "/") || str_find(pMap, "\\") || str_find(pPlayer, "/") || str_find(pPlayer, "\\"))
				return false;
			str_copy(m_Request.m_aSource, pSource);
			str_copy(m_Request.m_aMap, pMap);
			str_copy(m_Request.m_aPlayer, pPlayer);
			m_Request.m_WithPlayer = WithPlayer;
			m_Request.m_Time = Time;
			m_NextAttempt = std::chrono::nanoseconds(0);
			m_ReportedFailure = false;
			m_InvalidRecording = false;
			m_Pending = true;
			return true;
		}

		template<typename TOperations, typename TStop, typename TProgress, typename TNotify>
		EOutcome Try(std::chrono::nanoseconds Now, TOperations &Operations, const TStop &Stop, const TProgress &Progress, const TNotify &Notify, EAttempt Attempt = EAttempt::NORMAL, IEngine *pEngine = nullptr) noexcept
		{
			if(!m_Pending)
				return EOutcome::IDLE;
			const bool Force = Attempt == EAttempt::SHUTDOWN;
			if(m_Busy || (!Force && !m_pExpiredRemoval && Now < m_NextAttempt))
				return EOutcome::DEFERRED;
			if(m_pExpiredRemoval && !Force && Attempt != EAttempt::BEFORE_CAPTURE && !m_pExpiredRemoval->Finished())
				return EOutcome::DEFERRED;
			m_Busy = true;
			struct CBusyGuard
			{
				bool &m_Busy;
				~CBusyGuard() { m_Busy = false; }
			} BusyGuard{m_Busy};
			const CRequest Request = m_Request;
			try
			{
				const int Type = qmclient::media_paths::StorageType(Request.m_aSource);
				const auto FinishRemoval = [&] {
					const bool Removed = m_pExpiredRemoval->Finish();
					m_pExpiredRemoval.reset();
					if(Removed || Operations.DestinationAvailable(Request.m_aSource, Type))
					{
						m_Pending = false;
						return EOutcome::DISCARDED;
					}
					ReportOnce(Notify, false);
					return EOutcome::RETRY;
				};
				if(m_pExpiredRemoval)
				{
					const EOutcome Result = FinishRemoval();
					if(Result == EOutcome::DISCARDED || (!Force && Now < m_NextAttempt))
						return Result;
				}
				const auto Interval = std::chrono::seconds(1);
				m_NextAttempt = Now > std::chrono::nanoseconds::max() - Interval ? std::chrono::nanoseconds::max() : Now + Interval;
				const CStopResult StopResult = Stop();
				m_InvalidRecording |= !StopResult.m_ValidRecording;
				if(!StopResult.m_Stopped)
				{
					ReportOnce(Notify, false);
					return EOutcome::RETRY;
				}
				if(Request.m_Time <= 0)
				{
					if(Attempt == EAttempt::EXPIRED_PREPARATION && pEngine)
					{
						try
						{
							m_pExpiredRemoval = Operations.PrepareExpiredRemoval(Request.m_aSource, Type);
							if(m_pExpiredRemoval && pEngine->TryAddJob(m_pExpiredRemoval))
								return EOutcome::DEFERRED;
						}
						catch(...)
						{
							// 可能已入队，接手同一任务，不能另开一次删除。
						}
						if(m_pExpiredRemoval)
							return FinishRemoval();
					}
					if(!Operations.Remove(Request.m_aSource, Type))
					{
						ReportOnce(Notify, false);
						return EOutcome::RETRY;
					}
					m_Pending = false;
					return EOutcome::DISCARDED;
				}
				// 失败状态属于这份录像，后续回调或新连接不能把它恢复为可发布状态。
				if(m_InvalidRecording)
				{
					ReportOnce(Notify, false);
					return EOutcome::RETRY;
				}

				char aDirectory[IO_MAX_PATH_LENGTH];
				str_copy(aDirectory, Request.m_aSource);
				if(fs_parent_dir(aDirectory) != 0)
				{
					ReportOnce(Notify, false);
					return EOutcome::RETRY;
				}
				char aName[IO_MAX_PATH_LENGTH];
				if(Request.m_WithPlayer)
					str_format(aName, sizeof(aName), "%s_%d.%03d_%s.demo", Request.m_aMap, Request.m_Time / 1000, Request.m_Time % 1000, Request.m_aPlayer);
				else
					str_format(aName, sizeof(aName), "%s_%d.%03d.demo", Request.m_aMap, Request.m_Time / 1000, Request.m_Time % 1000);
				const std::string Destination = qmclient::media_paths::Join(aDirectory, aName);
				std::vector<std::string> vCleanup;
				bool NewBest = true;
				const auto Collect = [&](const char *pFilename, bool IsDirectory) {
					if(IsDirectory)
						return true;
					const int Time = CRaceHelper::TimeFromDemoFilename(pFilename, Request.m_aMap, Request.m_WithPlayer ? Request.m_aPlayer : nullptr);
					if(Time < 0)
						return true;
					if(Time > 0 && NewBest)
					{
						if(Request.m_Time >= Time)
							NewBest = false;
						else
						{
							std::string Path = qmclient::media_paths::Join(aDirectory, pFilename);
							if(Path.empty())
								return false;
							vCleanup.push_back(std::move(Path));
						}
					}
					Progress();
					return true;
				};
				if(Destination.empty() || !Operations.Enumerate(aDirectory, Type, Collect))
				{
					ReportOnce(Notify, false);
					return EOutcome::RETRY;
				}
				if(NewBest)
				{
					if(!Operations.DestinationAvailable(Destination.c_str(), Type) ||
						!Operations.Rename(Request.m_aSource, Destination.c_str(), Type))
					{
						ReportOnce(Notify, false);
						return EOutcome::RETRY;
					}
				}
				else if(!Operations.Remove(Request.m_aSource, Type))
				{
					ReportOnce(Notify, false);
					return EOutcome::RETRY;
				}

				// 已保存或已有更好记录后才清理旧项，清理失败不重放已完成的保存。
				m_Pending = false;
				bool CleanupFailed = false;
				for(const auto &Path : vCleanup)
				{
					try
					{
						CleanupFailed |= !Operations.Remove(Path.c_str(), Type);
					}
					catch(...)
					{
						CleanupFailed = true;
					}
				}
				if(CleanupFailed)
				{
					ReportOnce(Notify, true);
					return NewBest ? EOutcome::SAVED_CLEANUP_FAILED : EOutcome::DISCARDED_CLEANUP_FAILED;
				}
				return NewBest ? EOutcome::SAVED : EOutcome::DISCARDED;
			}
			catch(...)
			{
				ReportOnce(Notify, false);
				return EOutcome::RETRY;
			}
		}
	};
}

#endif
