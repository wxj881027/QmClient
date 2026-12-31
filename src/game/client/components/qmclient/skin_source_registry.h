#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_SOURCE_REGISTRY_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_SOURCE_REGISTRY_H

#include <engine/shared/jobs.h>

#include <game/client/components/qmclient/skin_name_index.h>
#include <game/client/components/qmclient/skin_source.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

class IStorage;

// 注册表每次保存都会整表重写，成本随皮肤目录规模增长。同一批下载完成时逐条写盘
// 会叠加成主线程停顿，因此除首次变更外只按固定间隔合并写入。
constexpr bool SkinSourceSaveShouldFlush(bool Pending, bool HasPreviousSave, int64_t NowNs, int64_t LastNs, int64_t IntervalNs)
{
	return Pending && (!HasPreviousSave || NowNs - LastNs >= IntervalNs);
}

// 记录 downloadedskins 中每个皮肤最后一次成功下载的来源，供设置页按来源过滤。
class CSkinSourceRegistry
{
public:
	static constexpr const char *FILE = "downloadedskins/skin_sources.json";

	void Load(IStorage *pStorage, const IJob *pJob = nullptr);
	bool Save(IStorage *pStorage);
	void Clear();

	std::optional<ESkinSource> Find(const char *pName) const;
	bool Set(const char *pName, ESkinSource Source);
	bool Empty() const;
	bool Dirty() const { return m_Dirty; }

private:
	friend class CSkinSourceSaveJob;
	using TSources = std::unordered_map<std::string, ESkinSource, CSkinNameIndex::SKeyHash, std::equal_to<>>;
	// 保存时只移交只读分桶。新下载写入时仅复制需要变更的桶，
	// 多次修改同一桶可以复用独占副本，worker 从不读取该副本。
	struct SBucket
	{
		std::shared_ptr<const TSources> m_pSaved;
		std::unique_ptr<TSources> m_pChanged;

		const TSources *Read() const { return m_pChanged ? m_pChanged.get() : m_pSaved.get(); }
		TSources &Edit();
	};
	std::array<SBucket, 64> m_aBuckets;
	CSkinSourceRegistry Snapshot();
	uint64_t m_Revision = 0;
	bool m_Dirty = false;
};

class CSkinSourceLoadJob final : public IJob
{
	IStorage *m_pStorage;
	CSkinSourceRegistry m_Result;
	void Run() override { m_Result.Load(m_pStorage, this); }

public:
	explicit CSkinSourceLoadJob(IStorage *pStorage) :
		m_pStorage(pStorage) { Abortable(true); }
	CSkinSourceRegistry TakeResult() { return std::move(m_Result); }
};

class CSkinSourceSaveJob : public IJob
{
	IStorage *m_pStorage;
	CSkinSourceRegistry m_Snapshot;
	uint64_t m_Revision;
	bool m_Saved = false;

	void Run() override;

public:
	CSkinSourceSaveJob(IStorage *pStorage, CSkinSourceRegistry &Registry);
	bool Saved() const { return State() == STATE_DONE && m_Saved; }
	void Acknowledge(CSkinSourceRegistry &Registry) const;
};

#endif
