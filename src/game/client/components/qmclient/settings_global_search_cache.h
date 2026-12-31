#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SETTINGS_GLOBAL_SEARCH_CACHE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SETTINGS_GLOBAL_SEARCH_CACHE_H

#include "search_answers.h"

#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/QmWikiDocs.h>

#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

struct SSettingsGlobalSearchResults
{
	std::vector<qm_card_registry::SCardSearchResult> m_vAllVisibleCards;
	// ID 来自静态注册表，跟本次筛选结果一起发布，渲染帧不再重建指针列表。
	std::vector<const char *> m_vVisibleIds;
	bool m_HasControls = false;
	qm_search_answers::SResult m_Answers;
	std::vector<qm_wiki_docs::SDdnetWikiMatch> m_vWikiMatches;

	SSettingsGlobalSearchResults() = default;
	SSettingsGlobalSearchResults(const SSettingsGlobalSearchResults &) = delete;
	SSettingsGlobalSearchResults &operator=(const SSettingsGlobalSearchResults &) = delete;

private:
	// 导航位置来自可重建的全局模型，缓存不能跨帧借用该模型的字符串。
	std::deque<std::string> m_vNavigationTabs;
	friend class CSettingsGlobalSearchCache;
};

// 完整准备查询键、答案、卡片及两份页内布局后才发布；资源不足保留旧快照并重试。
class CSettingsGlobalSearchCache
{
	struct SSnapshot;
	std::unique_ptr<SSnapshot> m_pSnapshot;
	uint64_t m_Revision = 0;
	qm_wiki_docs::CDdnetWikiIndex m_WikiIndex;

public:
	CSettingsGlobalSearchCache() noexcept;
	~CSettingsGlobalSearchCache();
	CSettingsGlobalSearchCache(const CSettingsGlobalSearchCache &) = delete;
	CSettingsGlobalSearchCache &operator=(const CSettingsGlobalSearchCache &) = delete;

	bool TryUpdate(const char *pQuery, const char *pLanguage, bool Sixup, uint64_t TextGeneration, const qm_card_order::CModel &SourceModel, IStorage *pStorage = nullptr);
	bool HasSnapshot() const noexcept { return m_pSnapshot != nullptr; }
	uint64_t Revision() const noexcept { return m_Revision; }
	const SSettingsGlobalSearchResults &Results() const;
	qm_card_order::CModel &OrderModel(bool MeasurementOnly);
};

#endif
