// Rank 回放缓存目录的文件枚举，以及“demo 浏览器是否已下载同一场次”的判定。
//
// 抽成独立的头文件工具（只依赖 IStorage）是为了能用真实存储做集成测试：
// 这两个判定直接决定“要不要重新下载”，判错时玩家看到的是“点了没反应”
// 或“下到了另一场回放”，都是没有崩溃日志的静默故障。
#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_DEMO_CACHE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_DEMO_CACHE_H

#include "media_paths.h"
#include "rank_demo_manifest.h"

#include <base/hash.h>
#include <base/str.h>

#include <engine/shared/config.h>
#include <engine/shared/qm_rank_ghost.h>
#include <engine/storage.h>

#include <cstdint>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace qmclient::rank_demo
{
	struct SCacheNameTime
	{
		std::string m_Name;
		time_t m_Modified = 0;
	};

	namespace detail
	{
		struct SCacheListContext
		{
			const char *m_pSuffix;
			std::vector<SCacheNameTime> m_vFiles;
		};

		inline int CacheListCallback(const CFsFileInfo *pInfo, int IsDir, int StorageType, void *pUser)
		{
			(void)StorageType;
			SCacheListContext *pCtx = (SCacheListContext *)pUser;
			// 后缀不区分大小写：文件名可能来自外部工具或旧版本，`.DEMO` 也要能列出来
			if(IsDir || !str_endswith_nocase(pInfo->m_pName, pCtx->m_pSuffix))
				return 0;
			pCtx->m_vFiles.push_back({pInfo->m_pName, pInfo->m_TimeModified});
			return 0;
		}
	} // namespace detail

	// 列出目录内指定后缀的文件（含修改时间）；目录不存在时返回空列表
	inline std::vector<SCacheNameTime> ListCacheFiles(IStorage *pStorage, const char *pDir, const char *pSuffix)
	{
		detail::SCacheListContext Context;
		Context.m_pSuffix = pSuffix;
		pStorage->ListDirectoryInfo(qmclient::media_paths::StorageType(pDir), pDir, detail::CacheListCallback, &Context);
		return std::move(Context.m_vFiles);
	}

	// ===== watchable.jsonl 磁盘缓存 =====
	// 正文落盘后按远端 Last-Modified + 正文 sha256 校验：Last-Modified 相同直接复用，
	// 200 响应再按 sha256 判断内容是否真的变化，避免每次启动重新下载与解析。
	inline constexpr size_t MANIFEST_CACHE_MAX_BYTES = 16 * 1024 * 1024;
	inline constexpr size_t MANIFEST_META_MAX_BYTES = 256;
	inline constexpr const char *MANIFEST_META_PREFIX = "QMWM1";

	struct SManifestCacheData
	{
		std::vector<SEntry> m_vEntries;
		SHA256_DIGEST m_Sha256{};
		bool m_HasSha256 = false;
		int64_t m_RemoteLastModified = 0;
		bool m_HasRemoteLastModified = false;
		bool m_Parsed = false;
	};

	// 磁盘缓存正文读取、JSON 解析、sha256 与元数据校验全部在 Rust 完成。
	inline bool ParseManifestMeta(const unsigned char *pData, size_t Size, int64_t &LastModified, SHA256_DIGEST &Sha256)
	{
		if(pData == nullptr || Size == 0 || Size > MANIFEST_META_MAX_BYTES)
			return false;
		return qm_rank_manifest_parse_meta(pData, Size, &LastModified, Sha256.data);
	}

	inline bool FormatManifestMeta(int64_t LastModified, const SHA256_DIGEST &Sha256, char *pBuffer, size_t BufferSize)
	{
		return qm_rank_manifest_format_meta(LastModified, Sha256.data, pBuffer, BufferSize);
	}

	inline bool LoadManifestCache(const char *pPath, const char *pMetaPath, SManifestCacheData &Out)
	{
		Out = SManifestCacheData{};
		if(pPath == nullptr || pPath[0] == '\0')
			return false;
		void *pHandle = qm_rank_manifest_cache_load(pPath, pMetaPath != nullptr ? pMetaPath : "", nullptr, 0);
		if(pHandle == nullptr)
			return false;
		struct SHandleGuard
		{
			void *m_pHandle;
			~SHandleGuard() { qm_rank_manifest_cache_free(m_pHandle); }
		} Guard{pHandle};
		try
		{
			const size_t Count = qm_rank_manifest_cache_count(pHandle);
			if(Count == 0)
				return false;
			Out.m_vEntries.reserve(Count);
			for(size_t Index = 0; Index < Count; ++Index)
			{
				QmRankEntryView View{};
				if(!qm_rank_manifest_cache_entry(pHandle, Index, &View))
				{
					Out = SManifestCacheData{};
					return false;
				}
				SEntry Entry;
				FillEntryFromView(View, Entry);
				Out.m_vEntries.push_back(std::move(Entry));
			}
		}
		catch(const std::bad_alloc &)
		{
			Out = SManifestCacheData{};
			return false;
		}
		Out.m_HasSha256 = qm_rank_manifest_cache_sha256(pHandle, Out.m_Sha256.data);
		const int64_t LastModified = qm_rank_manifest_cache_last_modified(pHandle);
		if(Out.m_HasSha256 && LastModified > 0)
		{
			Out.m_RemoteLastModified = LastModified;
			Out.m_HasRemoteLastModified = true;
		}
		Out.m_Parsed = true;
		return true;
	}

	// Rank 影子/回放缓存的稳定身份。必须保留完整 demo 名：
	// 同一 demo 的多名成员应共享缓存，不同 demo 即使成绩相同也绝不能串用。
	inline uint64_t RankGhostDemoNameHash(const std::string &Name)
	{
		// FNV-1a：只用于把超长文件名压到缓存路径预算内，不做安全哈希。
		uint64_t Hash = 1469598103934665603ULL;
		for(const char Char : Name)
		{
			Hash ^= (unsigned char)Char;
			Hash *= 1099511628211ULL;
		}
		return Hash;
	}

	inline std::string RankGhostDemoIdentity(const SEntry &Entry)
	{
		std::string Name = Entry.m_Demo;
		if(Name.size() > 3 && str_endswith_nocase(Name.c_str(), ".gz"))
			Name.resize(Name.size() - 3);
		if(Name.size() > 5 && str_endswith_nocase(Name.c_str(), ".demo"))
			Name.resize(Name.size() - 5);
		// 文件名段必须连同地图、名次、模式、成绩一起塞进 IO_MAX_PATH_LENGTH；
		// 超长 demo 名截断后附加全名哈希，避免只靠前缀相同而串用别人的回放。
		constexpr size_t MAX_IDENTITY_PREFIX = 96;
		const uint64_t Hash = RankGhostDemoNameHash(Name);
		std::string Identity = Name;
		str_sanitize_filename(Identity.data());
		if(Identity.size() > MAX_IDENTITY_PREFIX)
		{
			char aHash[32];
			str_format(aHash, sizeof(aHash), "_%016llx", (unsigned long long)Hash);
			Identity.resize(MAX_IDENTITY_PREFIX);
			Identity += aHash;
		}
		return Identity;
	}

	// 查找 demo 浏览器落盘的同一场次回放。
	// 必须匹配完整文件名（地图 + 名次 + ts + demo 名），不能只按地图前缀：
	// 同一地图存在多条历史 Rank 1，前缀匹配会把别的场次误当成当前条目。
	inline bool FindBrowserDownloadedDemo(IStorage *pStorage, const CConfig &Config, const SEntry &Entry, char *pPath, size_t PathSize)
	{
		if(pStorage == nullptr || pPath == nullptr || PathSize == 0)
			return false;
		const std::string ExpectedName = BrowserDemoFileName(Entry.m_Map.c_str(), Entry.m_Demo.c_str(), Entry.m_Ts, Entry.m_Rank);
		if(ExpectedName.empty() || qmclient::media_paths::HasParentSegment(ExpectedName))
			return false;
		const std::string Directory = qmclient::media_paths::Directory(pStorage, Config, qmclient::media_paths::EKind::DEMOS);
		if(Directory.empty())
			return false;
		for(const SCacheNameTime &File : ListCacheFiles(pStorage, Directory.c_str(), ".demo"))
		{
			if(str_comp_nocase(File.m_Name.c_str(), ExpectedName.c_str()) != 0)
				continue;
			const std::string Path = qmclient::media_paths::Join(Directory, File.m_Name);
			if(Path.empty() || Path.size() >= PathSize || qmclient::media_paths::HasParentSegment(Path))
				return false;
			str_copy(pPath, Path.c_str(), PathSize);
			return true;
		}
		return false;
	}
} // namespace qmclient::rank_demo

#endif
