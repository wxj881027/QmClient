#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_CATALOG_JOB_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_CATALOG_JOB_H

#include <base/hash.h>

#include <engine/shared/jobs.h>

#include <game/client/components/qmclient/skin_catalog_parse.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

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

	using TResidentKeys = std::unordered_set<std::string, CSkinNameIndex::SKeyHash, std::equal_to<>>;

	inline bool IsSpecialName(const char *pName)
	{
		return str_utf8_comp_nocase_num(pName, "x_", 2) == 0;
	}

	// 目录中的同一身份只展示一次。所有字符串均借自只读表，仅在持有该版目录时可用。
	struct SMatch
	{
		const char *m_pDisplayName = nullptr;
		const char *m_pDownloadName = nullptr;
		ESkinSourceMask m_DisplaySources = ESkinSourceMask::NONE;
		ESkinSourceMask m_RequestSources = ESkinSourceMask::NONE;
		int m_OfficialReleaseDate = 0;
		const char *m_pOfficialCreator = nullptr;

		void Include(const SEntry &Entry)
		{
			if(!m_pDisplayName)
				m_pDisplayName = Entry.m_Name.c_str();
			if(CSkinNameIndex::PreferSpelling(m_pDownloadName, Entry.m_Name.c_str()))
				m_pDownloadName = Entry.m_Name.c_str();
			m_DisplaySources |= Entry.m_DisplaySources;
			m_RequestSources |= Entry.m_RequestSources;
			if(Entry.m_OfficialReleaseDate != 0)
				m_OfficialReleaseDate = Entry.m_OfficialReleaseDate;
			if(!Entry.m_OfficialCreator.empty())
				m_pOfficialCreator = Entry.m_OfficialCreator.c_str();
		}
	};

	// 按首次发布的先后持有各来源，更新只替换对应表。列表任务复制少量共享指针，
	// 不再逐个复制目录节点，也不在主线程把线上目录重复写入本地文件名索引。
	class CDirectory
	{
		std::vector<std::shared_ptr<const TEntryMap>> m_vTables;

	public:
		void Clear() { m_vTables.clear(); }

		void Publish(const std::shared_ptr<const TEntryMap> &pOld, const std::shared_ptr<const TEntryMap> &pNew)
		{
			const auto It = std::find(m_vTables.begin(), m_vTables.end(), pOld);
			if(It == m_vTables.end())
				m_vTables.push_back(pNew);
			else
				*It = pNew;
		}

		SMatch Find(SSkinNameLookup Name) const
		{
			SMatch Match;
			for(const auto &pTable : m_vTables)
			{
				const auto It = pTable->find(Name);
				if(It != pTable->end())
					Match.Include(It->second);
			}
			return Match;
		}

		// 已有容器会按本地状态、选中和收藏规则单独处理。即使该行被筛掉，也不能从另一来源补回。
		template<typename TCancelled, typename TVisitor>
		bool VisitDeferred(const TResidentKeys &ResidentKeys, ESkinListFilter Filter, TCancelled &&Cancelled, TVisitor &&Visitor) const
		{
			return Visit([&](const std::string &Key, const SMatch &Match) {
				if(Cancelled())
					return false;
				if(!ResidentKeys.contains(Key) && !IsSpecialName(Match.m_pDisplayName) &&
					SkinListFilterMatches(Match.m_DisplaySources, Filter))
					Visitor(Match);
				return true;
			});
		}

		// 批量生成列表时只访问每个身份的首个条目，后续来源补齐标记和作者。
		template<typename TVisitor>
		bool Visit(TVisitor &&Visitor) const
		{
			for(size_t Index = 0; Index < m_vTables.size(); ++Index)
			{
				for(const auto &[Key, Entry] : *m_vTables[Index])
				{
					const SSkinNameLookup Name{Entry.m_Name.c_str(), Key};
					SMatch Match;
					for(size_t Other = 0; Other < m_vTables.size(); ++Other)
					{
						if(Other == Index)
						{
							Match.Include(Entry);
							continue;
						}
						const auto It = m_vTables[Other]->find(Name);
						if(It == m_vTables[Other]->end())
							continue;
						if(Other < Index)
							break;
						Match.Include(It->second);
					}
					if(Match.m_pDisplayName && !Visitor(Key, Match))
						return false;
				}
			}
			return true;
		}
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
