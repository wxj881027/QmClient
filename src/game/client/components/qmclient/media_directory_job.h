#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MEDIA_DIRECTORY_JOB_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MEDIA_DIRECTORY_JOB_H

#include "media_migration.h"

#include <base/log.h>

#include <engine/shared/jobs.h>

#include <atomic>
#include <exception>
#include <string>
#include <utility>

namespace qmclient::media_migration
{
	class CMigrateDirectoryJob final : public IJob
	{
		IStorage *m_pStorage = nullptr;
		std::string m_From;
		std::string m_To;
		std::atomic<bool> m_Cancel{false};
		SProgress m_Progress;
		SResult m_Result;

		void Run() override
		try
		{
			m_Result = Migrate(m_pStorage, m_From, m_To, &m_Cancel, &m_Progress);
		}
		catch(const std::exception &Error)
		{
			m_Result.m_Success = false;
			m_Result.m_Cancelled = false;
			m_Result.m_Error = Error.what();
			log_error("media_migration", "Directory migration failed: %s", Error.what());
		}
		catch(...)
		{
			m_Result.m_Success = false;
			m_Result.m_Cancelled = false;
			m_Result.m_Error = "unknown exception";
			log_error("media_migration", "Directory migration failed with an unknown exception");
		}

	public:
		CMigrateDirectoryJob(IStorage *pStorage, std::string From, std::string To) :
			m_pStorage(pStorage), m_From(std::move(From)), m_To(std::move(To))
		{
			Abortable(true);
		}

		bool Abort() override
		{
			m_Cancel.store(true);
			return true;
		}

		const SProgress &Progress() const { return m_Progress; }
		SResult TakeResult() { return std::move(m_Result); }
	};
} // namespace qmclient::media_migration

#endif
