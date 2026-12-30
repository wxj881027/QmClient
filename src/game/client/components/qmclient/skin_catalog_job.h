#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_CATALOG_JOB_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_CATALOG_JOB_H

#include <base/hash.h>

#include <engine/shared/jobs.h>

#include <game/client/components/qmclient/skin_catalog_parse.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>

class IHttpRequest;
class IStorage;

namespace qm_skin_catalog
{
	struct SSource
	{
		std::string m_Url;
		std::string m_CachePath;
		EFormat m_Format = EFormat::DIRECTORY_HTML;
		ESkinSourceMask m_DisplaySources = ESkinSourceMask::NONE;
		ESkinSourceMask m_RequestSources = ESkinSourceMask::NONE;
	};

	struct SSnapshot
	{
		std::optional<SHA256_DIGEST> m_ContentHash;
		std::shared_ptr<const TEntryMap> m_pEntries;
	};

	// 离线缓存与网络响应走同一套解析和校验。任务只持有快照，不回调皮肤组件。
	class CLoadJob final : public IJob
	{
	public:
		static constexpr unsigned MAX_BYTES = 16 * 1024 * 1024;

		CLoadJob(SSource Source, IStorage &Storage);
		CLoadJob(SSource Source, std::shared_ptr<IHttpRequest> pResponse, SSnapshot Previous, std::shared_ptr<const std::string> pWritePath);
		static bool ReadCache(IStorage &Storage, const SSource &Source, SSnapshot &Snapshot, const IJob *pJob = nullptr);

		bool Success() const { return State() == STATE_DONE && m_Snapshot.m_pEntries; }
		SSnapshot TakeSnapshot() { return std::move(m_Snapshot); }

	private:
		void Run() override;
		static bool Parse(const SSource &Source, const void *pFileData, size_t FileSize, SSnapshot &Snapshot, const IJob *pJob = nullptr, const SHA256_DIGEST *pResponseHash = nullptr);

		SSource m_Source;
		IStorage *m_pStorage = nullptr;
		std::shared_ptr<const std::string> m_pWritePath;
		std::shared_ptr<IHttpRequest> m_pResponse;
		SSnapshot m_Previous;
		SSnapshot m_Snapshot;
	};
}

#endif
