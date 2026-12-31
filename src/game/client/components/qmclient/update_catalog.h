#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_CATALOG_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_CATALOG_H

#include "update_sources.h"

#include <base/io.h>
#include <base/logger.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/http.h>
#include <engine/shared/json.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>

#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace qm_update
{
	inline constexpr const char *MIRROR_CATALOG_CACHE_FILE = "qmclient/cache/network/update_mirrors.json";
	inline constexpr size_t MIRROR_CATALOG_MAX_BYTES = 512 * 1024;
	inline constexpr size_t MIRROR_CATALOG_MAX_SOURCES = 48;
	inline constexpr int64_t MIRROR_CATALOG_REFRESH_SECONDS = 6 * 60 * 60;
	inline constexpr int64_t MIRROR_CATALOG_RETRY_SECONDS = 15 * 60;

	inline bool IsSafeCatalogBase(const std::string &Base)
	{
		if(Base.size() > 512 || Base.compare(0, 8, "https://") != 0)
			return false;
		if(Base.find_first_of(" \t\r\n\\?#@") != std::string::npos)
			return false;
		if(Base.find("://", 8) != std::string::npos)
			return false;
		const size_t HostStart = 8;
		if(Base.size() <= HostStart)
			return false;
		const size_t HostEnd = Base.find('/', HostStart);
		if(HostEnd == HostStart)
			return false;
		if(HostEnd == std::string::npos && Base.find(':', HostStart) != std::string::npos)
			return false;
		return true;
	}

	// 只读取镜像目录的 URL 字段；网站测速值不进入客户端排序。
	inline bool ParseUpdateMirrorCatalog(const char *pJson, size_t Size, std::vector<CSource> &vSources)
	{
		vSources.clear();
		if(!pJson || Size == 0 || Size > MIRROR_CATALOG_MAX_BYTES)
			return false;
		json_value *pRoot = JsonParse(pJson, Size);
		if(!pRoot)
			return false;
		if(pRoot->type != json_object)
		{
			json_value_free(pRoot);
			return false;
		}
		const json_value *pMirrors = json_object_get(pRoot, "mirrors");
		if(pMirrors == &json_value_none || pMirrors->type != json_array)
		{
			json_value_free(pRoot);
			return false;
		}
		std::unordered_set<std::string> Seen;
		const int Count = json_array_length(pMirrors);
		for(int Index = 0; Index < Count && vSources.size() < MIRROR_CATALOG_MAX_SOURCES; ++Index)
		{
			const json_value *pItem = json_array_get(pMirrors, Index);
			if(!pItem || pItem->type != json_object)
				continue;
			const json_value *pStatus = json_object_get(pItem, "status");
			const json_value *pBase = json_object_get(pItem, "base");
			const json_value *pPathPrefix = json_object_get(pItem, "pathPrefix");
			if(pStatus == &json_value_none || pStatus->type != json_string ||
				pBase == &json_value_none || pBase->type != json_string)
				continue;
			const char *pStatusValue = json_string_get(pStatus);
			const char *pBaseValue = json_string_get(pBase);
			if(!pStatusValue || !pBaseValue || str_comp(pStatusValue, "ok") != 0)
				continue;
			std::string Base = pBaseValue;
			if(!IsSafeCatalogBase(Base))
				continue;
			if(Base.back() != '/')
				Base.push_back('/');
			std::string PathPrefix;
			if(pPathPrefix != &json_value_none)
			{
				if(pPathPrefix->type != json_string)
					continue;
				const char *pPathPrefixValue = json_string_get(pPathPrefix);
				if(!pPathPrefixValue)
					continue;
				PathPrefix = pPathPrefixValue;
				while(PathPrefix.size() > 1 && PathPrefix.back() == '/')
					PathPrefix.pop_back();
			}
			std::string SourcePathPrefix;
			if(PathPrefix == "https://github.com")
				SourcePathPrefix.clear();
			else if(PathPrefix == "github.com")
				SourcePathPrefix = "github.com";
			else
				continue;
			const json_value *pKey = json_object_get(pItem, "key");
			std::string Key = pKey != &json_value_none && pKey->type == json_string && json_string_get(pKey) ? json_string_get(pKey) : "";
			if(Key.empty())
			{
				const size_t HostStart = 8;
				const size_t HostEnd = Base.find('/', HostStart);
				Key = Base.substr(HostStart, HostEnd - HostStart);
			}
			if(Key.size() > 64 || Key.find_first_of(" \t\r\n/\\@?#") != std::string::npos)
				continue;
			std::string DedupKey;
			DedupKey.reserve(Base.size() + 1 + SourcePathPrefix.size());
			DedupKey.append(Base).push_back('|');
			DedupKey.append(SourcePathPrefix);
			if(!Seen.insert(std::move(DedupKey)).second)
				continue;
			CSource Source;
			Source.m_Prefix = Base;
			Source.m_Group = "remote:" + Key;
			Source.m_Priority = 100 + static_cast<int>(vSources.size());
			Source.m_Resources = RELEASE;
			Source.m_PathPrefix = std::move(SourcePathPrefix);
			vSources.push_back(std::move(Source));
		}
		json_value_free(pRoot);
		return !vSources.empty();
	}

	class CUpdateMirrorCatalog
	{
		std::vector<CSource> m_vSources;
		std::shared_ptr<IHttpRequest> m_pRequest;
		double m_LastAttempt = -1.0e9;
		double m_NextFetch = 0.0;
		bool m_Loaded = false;

		static void StoreCache(IStorage &Storage, const void *pData, size_t Size)
		{
			if(!qm_storage::EnsureFolder(&Storage, qm_storage::CACHE_NETWORK_DIR))
				return;
			IOHANDLE File = Storage.OpenFile(MIRROR_CATALOG_CACHE_FILE, IOFLAG_WRITE, IStorage::TYPE_SAVE);
			if(!File)
				return;
			io_write(File, pData, Size);
			io_close(File);
		}

	public:
		void LoadCache(IStorage &Storage)
		{
			void *pRaw = nullptr;
			unsigned Size = 0;
			if(!Storage.ReadFile(MIRROR_CATALOG_CACHE_FILE, IStorage::TYPE_SAVE, &pRaw, &Size) || !pRaw || Size == 0 || Size > MIRROR_CATALOG_MAX_BYTES)
			{
				if(pRaw)
					free(pRaw);
				return;
			}
			std::vector<CSource> vSources;
			if(ParseUpdateMirrorCatalog(static_cast<const char *>(pRaw), Size, vSources))
			{
				m_vSources = std::move(vSources);
				m_Loaded = true;
				log_info("qm-update", "Loaded %zu cached mirror candidates", m_vSources.size());
			}
			free(pRaw);
		}

		const std::vector<CSource> &Sources() const { return m_vSources; }
		bool HasSources() const { return !m_vSources.empty(); }
		bool Running() const { return m_pRequest && !m_pRequest->Done(); }
		bool Pending() const { return m_pRequest != nullptr; }

		void Abort()
		{
			auto pRequest = std::move(m_pRequest);
			try
			{
				if(pRequest && !pRequest->Done() && !pRequest->IsAbortRequested())
					pRequest->Abort();
			}
			catch(...)
			{
				// 退出阶段只解除网络请求，不把取消失败传播到主循环。
			}
		}

		bool FetchIfDue(IHttp &Http, double Now, const std::function<void(const std::shared_ptr<IHttpRequest> &)> &Submit = {})
		{
			if(m_pRequest)
				return false;
			if(Now < m_NextFetch)
				return false;
			std::shared_ptr<IHttpRequest> pRequest;
			try
			{
				pRequest = HttpGet(MIRROR_CATALOG_URL);
				if(!pRequest)
					return false;
				pRequest->Timeout(CTimeout{5000, 10000, 1, 5});
				pRequest->MaxResponseSize(MIRROR_CATALOG_MAX_BYTES);
				pRequest->LogProgress(HTTPLOG::FAILURE);
				if(Submit)
					Submit(pRequest);
				else
					Http.Run(pRequest);
			}
			catch(...)
			{
				if(pRequest)
				{
					try
					{
						pRequest->Abort();
					}
					catch(...)
					{
					}
				}
				m_LastAttempt = Now;
				m_NextFetch = Now + static_cast<double>(MIRROR_CATALOG_RETRY_SECONDS);
				return false;
			}
			m_LastAttempt = Now;
			m_pRequest = std::move(pRequest);
			return true;
		}

		bool Poll(IStorage &Storage)
		{
			if(!m_pRequest || !m_pRequest->Done())
				return false;
			auto pRequest = std::move(m_pRequest);
			const double Now = time_get() / static_cast<double>(time_freq());
			if(pRequest->State() != EHttpState::DONE || pRequest->StatusCode() != 200)
			{
				m_NextFetch = Now + static_cast<double>(MIRROR_CATALOG_RETRY_SECONDS);
				log_warn("qm-update", "Mirror catalog request failed; keeping %zu known candidates", m_vSources.size());
				return false;
			}
			unsigned char *pData = nullptr;
			size_t Size = 0;
			pRequest->Result(&pData, &Size);
			std::vector<CSource> vSources;
			if(!pData || Size == 0 || !ParseUpdateMirrorCatalog(reinterpret_cast<const char *>(pData), Size, vSources))
			{
				m_NextFetch = Now + static_cast<double>(MIRROR_CATALOG_RETRY_SECONDS);
				log_warn("qm-update", "Mirror catalog response was rejected; keeping %zu known candidates", m_vSources.size());
				return false;
			}
			m_vSources = std::move(vSources);
			m_Loaded = true;
			m_NextFetch = Now + static_cast<double>(MIRROR_CATALOG_REFRESH_SECONDS);
			StoreCache(Storage, pData, Size);
			log_info("qm-update", "Loaded %zu remote mirror candidates", m_vSources.size());
			return true;
		}
	};
}
#endif
