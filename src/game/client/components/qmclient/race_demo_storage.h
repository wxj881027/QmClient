#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_RACE_DEMO_STORAGE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_RACE_DEMO_STORAGE_H

#include "media_paths.h"

#include <base/fs.h>
#include <base/fs_path.h>
#include <base/io.h>

#include <engine/demo.h>
#include <engine/engine.h>
#include <engine/shared/demo_output.h>
#include <engine/shared/jobs.h>

#include <game/client/race.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace qm_race_demo
{
	// 任务持有已核实的临时路径和可选的独占封口对象，不借用客户端、存储或原录像器。
	class CExpiredRemovalJob final : public IJob
	{
		const std::string m_Path;
		std::unique_ptr<IDemoRecorder::IDetachedStop> m_pStop;
		std::once_flag m_Once;
		using EResult = IDemoRecorder::IDetachedStop::EResult;
		EResult m_Result = EResult::FAILED;

		void Run() override { Finish(true); }

	public:
		explicit CExpiredRemovalJob(std::string Path) :
			IJob(EPriority::BACKGROUND), m_Path(std::move(Path)) {}

		// 只在任务入队前执行，成功后封口和删除由同一次 Finish 独占。
		bool TryDetach(IDemoRecorder &Recorder, const char *pSource) noexcept
		{
			m_pStop = Recorder.DetachExpiredPreparation(pSource);
			return m_pStop != nullptr;
		}

		bool Detached() const { return m_pStop != nullptr; }

		EResult Finish(bool AllowRetry = false)
		{
			// 主线程和工作线程只允许一个接手。返回时两边都已能读到本次结果。
			std::call_once(m_Once, [this, AllowRetry] {
				try
				{
					if(m_pStop)
						m_Result = m_pStop->FinishAndRemove(m_Path.c_str(), AllowRetry);
					else if(fs_remove(m_Path.c_str()) == 0)
						m_Result = EResult::REMOVED;
				}
				catch(...)
				{
					m_Result = EResult::FAILED;
				}
			});
			return m_Result;
		}

		// 仅在 Finish 返回 RETRY 后由主线程调用。新任务分配成功后再移交句柄。
		std::shared_ptr<CExpiredRemovalJob> TakeRetry()
		{
			auto pRetry = std::make_shared<CExpiredRemovalJob>(m_Path);
			pRetry->m_pStop = std::move(m_pStop);
			return pRetry;
		}

		EResult FinishLastAttempt() noexcept
		{
			return m_pStop->FinishAndRemove(m_Path.c_str(), false);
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

	public:
		struct SOldRecord
		{
			std::string m_Path;
			std::string m_Absolute;
			std::unique_ptr<void, decltype(&io_close)> m_pIdentity;
		};

		explicit CStorageOperations(IStorage &Storage) :
			m_Storage(Storage) {}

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

		// 目录扫描和实际清理之间可能有加载画面回调或另一个客户端写入同名录像。
		std::optional<SOldRecord> ObserveRecord(std::string Path)
		{
			std::string Absolute;
			if(Path.empty() || !demo_output::Resolve(m_Storage, Path.c_str(), Absolute))
				return std::nullopt;
			std::error_code Error;
			if(!std::filesystem::is_regular_file(std::filesystem::symlink_status(fs_path_from_utf8(Absolute), Error)) || Error)
				return std::nullopt;
			std::unique_ptr<void, decltype(&io_close)> pIdentity(io_open_read_regular_checked(Absolute.c_str(), nullptr), &io_close);
			if(!pIdentity)
				return std::nullopt;
			return SOldRecord{std::move(Path), std::move(Absolute), std::move(pIdentity)};
		}

		bool RemoveRecord(const SOldRecord &Record)
		{
			std::error_code Error;
			if(!std::filesystem::is_regular_file(std::filesystem::symlink_status(fs_path_from_utf8(Record.m_Absolute), Error)) || Error)
				return false;
			demo_output::CCapturedSource Source;
			if(!Source.Claim(Record.m_pIdentity.get(), Record.m_Absolute.c_str()) ||
				!m_Storage.RemoveFile(Source.Filename(), IStorage::TYPE_ABSOLUTE))
				return false;
			Source.Removed();
			return true;
		}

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

		IDemoRecorder::IRaceCapture::EResult CommitCapture(IDemoRecorder::IRaceCapture &Capture, const char *pTarget)
		{
			return Capture.Commit(m_Storage, pTarget);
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
			// 占用目标的文件可能在前一次检查后才出现。
			return m_Storage.MoveFileNoReplace(pSource, pDestination, Type);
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
		std::shared_ptr<IDemoRecorder::IRaceCapture> m_pCapture;
		bool m_Pending = false;
		bool m_Busy = false;
		bool m_ReportedFailure = false;
		bool m_InvalidRecording = false;
		unsigned m_TemporarySequence = 0;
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

		bool ReserveCapture(IDemoRecorder &Recorder, const char *pSource)
		{
			if(!CanStartCapture() || m_pCapture)
				return false;
			m_pCapture = Recorder.ReserveRaceCapture(pSource);
			return m_pCapture != nullptr;
		}

		std::string TemporaryPath(const std::string &Directory, const char *pMap, int ProcessId) const
		{
			char aSuffix[64];
			if(m_TemporarySequence == 0)
				str_format(aSuffix, sizeof(aSuffix), "_tmp_%d.demo", ProcessId);
			else
				str_format(aSuffix, sizeof(aSuffix), "_tmp_%d_%u.demo", ProcessId, m_TemporarySequence);
			return qmclient::media_paths::Join(Directory, std::string(pMap) + aSuffix);
		}

		std::string SelectTemporaryPath(CStorageOperations &Operations, const std::string &Directory, const char *pMap, int ProcessId)
		{
			if(!CanStartCapture() || m_pCapture)
				return {};
			// 崩溃残留或 PID 复用时换名。一次起跑只检查有限个候选，下一次从上次停下的位置继续。
			for(int Attempt = 0; Attempt < 16; ++Attempt)
			{
				const auto Path = TemporaryPath(Directory, pMap, ProcessId);
				bool Present = false;
				if(Path.empty() || !Operations.Exists(Path.c_str(), qmclient::media_paths::StorageType(Path.c_str()), Present))
					return {};
				if(!Present)
					return Path;
				++m_TemporarySequence;
			}
			return {};
		}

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
		EOutcome Try(std::chrono::nanoseconds Now, TOperations &Operations, const TStop &Stop, const TProgress &Progress, const TNotify &Notify, EAttempt Attempt = EAttempt::NORMAL, IEngine *pEngine = nullptr, IDemoRecorder *pExpiringRecorder = nullptr) noexcept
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
				CFinalizer &m_Owner;
				~CBusyGuard()
				{
					if(!m_Owner.m_Pending)
						m_Owner.m_pCapture.reset();
					m_Owner.m_Busy = false;
				}
			} BusyGuard{*this};
			const CRequest Request = m_Request;
			try
			{
				const int Type = qmclient::media_paths::StorageType(Request.m_aSource);
				const auto ScheduleNextAttempt = [&] {
					const auto Interval = std::chrono::seconds(1);
					m_NextAttempt = Now > std::chrono::nanoseconds::max() - Interval ? std::chrono::nanoseconds::max() : Now + Interval;
				};
				const auto PreserveSource = [&] {
					// 无法再核对身份时不按原路径重试。保留原文件，本进程后续录制换用新临时名。
					++m_TemporarySequence;
					m_Pending = false;
					ReportOnce(Notify, Request.m_Time <= 0);
					return EOutcome::DISCARDED_CLEANUP_FAILED;
				};
				using ECommit = IDemoRecorder::IRaceCapture::EResult;
				const auto CommitSource = [&](const char *pTarget) {
					if(m_pCapture)
						return Operations.CommitCapture(*m_pCapture, pTarget);
					// 调用方直接托管的已关闭文件仍由其存储层处理。
					const bool Done = pTarget ? Operations.Rename(Request.m_aSource, pTarget, Type) : Operations.Remove(Request.m_aSource, Type);
					return Done ? ECommit::COMMITTED : ECommit::RETRY;
				};
				const auto FinishRemoval = [&] {
					using EResult = IDemoRecorder::IDetachedStop::EResult;
					auto Result = m_pExpiredRemoval->Finish();
					if(Result == EResult::RETRY && Attempt == EAttempt::NORMAL && pEngine)
					{
						if(Now < m_NextAttempt)
							return EOutcome::DEFERRED;
						ScheduleNextAttempt();
						try
						{
							m_pExpiredRemoval = m_pExpiredRemoval->TakeRetry();
							if(pEngine->TryAddJob(m_pExpiredRemoval))
								return EOutcome::DEFERRED;
						}
						catch(...)
						{
							// 分配失败时旧任务还持有句柄。入队后抛出时与工作线程共用新任务。
						}
						Result = m_pExpiredRemoval->Finish();
					}
					if(Result == EResult::RETRY)
						Result = m_pExpiredRemoval->FinishLastAttempt();
					const bool Removed = Result == EResult::REMOVED;
					const bool HadRecorder = m_pExpiredRemoval->Detached();
					m_pExpiredRemoval.reset();
					if(HadRecorder && !Removed)
						return PreserveSource();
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
					if(Result != EOutcome::RETRY || (!Force && Now < m_NextAttempt))
						return Result;
				}
				ScheduleNextAttempt();
				std::shared_ptr<CExpiredRemovalJob> pRemoval;
				if(Attempt == EAttempt::EXPIRED_PREPARATION && Request.m_Time <= 0 && pEngine)
				{
					try
					{
						pRemoval = Operations.PrepareExpiredRemoval(Request.m_aSource, Type);
					}
					catch(...)
					{
						// 路径检查或任务分配失败，录像器仍拥有文件。
					}
				}

				const bool AlreadyClosed = m_pCapture && !m_pCapture->Recording();
				if(!AlreadyClosed && Attempt == EAttempt::EXPIRED_PREPARATION && Request.m_Time == -1 && pExpiringRecorder)
				{
					// 交接失败也不能先关闭再按名字删文件，路径或录像器都可能已被复用。
					if(!pExpiringRecorder->IsRecording() || str_comp(pExpiringRecorder->CurrentFilename(), Request.m_aSource) != 0)
						return PreserveSource();
					if(!pRemoval || !pRemoval->TryDetach(*pExpiringRecorder, Request.m_aSource))
					{
						// 同步删除也通过录像器持有的文件句柄核对身份。
						try
						{
							if(pExpiringRecorder->Stop(IDemoRecorder::EStopMode::REMOVE_FILE) != 0)
								return PreserveSource();
						}
						catch(...)
						{
							return PreserveSource();
						}
						m_Pending = false;
						return EOutcome::DISCARDED;
					}
				}
				else
				{
					// 断线期间引擎可能已停录，不能再停掉后来复用同一录像器的另一场比赛。
					const CStopResult StopResult = AlreadyClosed ? CStopResult{true, !m_pCapture->Failed()} : Stop();
					m_InvalidRecording |= !StopResult.m_ValidRecording;
					if(!StopResult.m_Stopped)
					{
						ReportOnce(Notify, false);
						return EOutcome::RETRY;
					}
				}
				if(Request.m_Time <= 0)
				{
					if(pRemoval && (!m_pCapture || pRemoval->Detached()))
					{
						m_pExpiredRemoval = std::move(pRemoval);
						try
						{
							if(pEngine->TryAddJob(m_pExpiredRemoval))
								return EOutcome::DEFERRED;
						}
						catch(...)
						{
							// 可能已入队，接手同一任务，不能另开一次删除。
						}
						return FinishRemoval();
					}
					const auto Discard = CommitSource(nullptr);
					if(Discard == ECommit::REPLACED)
						return PreserveSource();
					if(Discard == ECommit::RETRY)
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
				// 同一地图和玩家一般只有一份旧最佳。历史录像过多时只清理本次能安全持有的部分，
				// 不跨尝试保留句柄，也不让清理所需的内存、权限或句柄影响新成绩发布。
				constexpr size_t MAX_CLEANUP_FILES = 16;
				std::vector<CStorageOperations::SOldRecord> vCleanup;
				bool CleanupFailed = false;
				const auto PrepareCleanup = [&](const char *pFilename) {
					if(CleanupFailed)
						return;
					if(vCleanup.size() == MAX_CLEANUP_FILES)
					{
						CleanupFailed = true;
						return;
					}
					try
					{
						auto Path = qmclient::media_paths::Join(aDirectory, pFilename);
						// 某些文件系统会再次枚举在扫描期间重建的同名目录项，第一份身份仍然有效。
						for(const auto &Previous : vCleanup)
							if(Previous.m_Path == Path)
								return;
						auto Record = Operations.ObserveRecord(std::move(Path));
						if(Record)
						{
							vCleanup.push_back(std::move(*Record));
							return;
						}
					}
					catch(...)
					{
					}
					// 若句柄已经不足，优先让封口和发布可以再次打开待保存的文件。
					vCleanup.clear();
					CleanupFailed = true;
				};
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
							PrepareCleanup(pFilename);
					}
					Progress();
					return true;
				};
				if(Destination.empty() || !Operations.Enumerate(aDirectory, Type, Collect))
				{
					ReportOnce(Notify, false);
					return EOutcome::RETRY;
				}
				if(NewBest && !Operations.DestinationAvailable(Destination.c_str(), Type))
				{
					ReportOnce(Notify, false);
					return EOutcome::RETRY;
				}
				const auto Result = CommitSource(NewBest ? Destination.c_str() : nullptr);
				if(Result == ECommit::REPLACED)
					return PreserveSource();
				if(Result == ECommit::RETRY)
				{
					ReportOnce(Notify, false);
					return EOutcome::RETRY;
				}

				// 已保存或已有更好记录后才清理旧项，清理失败不重放已完成的保存。
				m_Pending = false;
				for(const auto &Record : vCleanup)
				{
					try
					{
						CleanupFailed |= !Operations.RemoveRecord(Record);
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
