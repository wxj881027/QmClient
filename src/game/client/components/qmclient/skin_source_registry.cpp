#include <base/system.h>

#include <engine/shared/json.h>
#include <engine/shared/jsonwriter.h>
#include <engine/storage.h>

#include <game/client/components/qmclient/skin_source_registry.h>

#include <bit>
#include <cstdlib>
#include <limits>

namespace
{
	size_t SkinShardHash(std::string_view Key)
	{
		// MSVC 的 unordered_map 用低位选择桶，外层分片避免重复截取相同位。
		return std::rotl(CSkinNameIndex::SKeyHash{}(Key), std::numeric_limits<size_t>::digits / 2);
	}
}

CSkinSourceRegistry::TSources &CSkinSourceRegistry::SBucket::Edit()
{
	if(!m_pChanged)
	{
		m_pChanged = m_pSaved ? std::make_unique<TSources>(*m_pSaved) : std::make_unique<TSources>();
		m_pSaved.reset();
	}
	return *m_pChanged;
}

CSkinSourceRegistry CSkinSourceRegistry::Snapshot()
{
	CSkinSourceRegistry Result;
	for(size_t i = 0; i < m_aBuckets.size(); ++i)
	{
		auto &Bucket = m_aBuckets[i];
		if(Bucket.m_pChanged)
			Bucket.m_pSaved = std::move(Bucket.m_pChanged);
		Result.m_aBuckets[i].m_pSaved = Bucket.m_pSaved;
	}
	Result.m_Dirty = m_Dirty;
	return Result;
}

void CSkinSourceRegistry::Load(IStorage *pStorage, const IJob *pJob)
{
	++m_Revision;
	m_aBuckets = {};
	m_Dirty = false;
	if(pStorage == nullptr)
		return;

	void *pFileData = nullptr;
	unsigned FileSize = 0;
	const bool Read = pStorage->ReadFile(FILE, IStorage::TYPE_SAVE, &pFileData, &FileSize);
	std::unique_ptr<void, decltype(&free)> pFile(pFileData, free);
	if(!Read || (pJob && pJob->State() == IJob::STATE_ABORTED))
		return;

	std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(JsonParse(static_cast<const char *>(pFile.get()), FileSize), json_value_free);
	pFile.reset();
	if(pRoot == nullptr)
		return;

	const json_value &Sources = (*pRoot)["sources"];
	if(Sources.type == json_object)
	{
		for(unsigned Index = 0; Index < Sources.u.object.length; ++Index)
		{
			if(pJob && pJob->State() == IJob::STATE_ABORTED)
				return;
			const json_value *pValue = Sources.u.object.values[Index].value;
			if(pValue == nullptr || pValue->type != json_string)
				continue;
			const ESkinSource Source = SkinSourceFromName(json_string_get(pValue));
			if(Source == ESkinSource::UNKNOWN || Source == ESkinSource::LOCAL)
				continue;
			Set(Sources.u.object.values[Index].name, Source);
		}
	}
	m_Dirty = false;
}

bool CSkinSourceRegistry::Save(IStorage *pStorage)
{
	if(pStorage == nullptr || (!m_Dirty && pStorage->FileExists(FILE, IStorage::TYPE_SAVE)))
		return true;

	char aTemp[IO_MAX_PATH_LENGTH];
	IStorage::FormatTmpPath(aTemp, sizeof(aTemp), FILE);
	IOHANDLE File = pStorage->OpenFile(aTemp, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	if(File == nullptr)
		return false;

	bool Written = false;
	{
		CJsonFileWriter Writer(File);
		Writer.BeginObject();
		Writer.WriteAttribute("version");
		Writer.WriteIntValue(1);
		Writer.WriteAttribute("sources");
		Writer.BeginObject();
		for(const auto &Bucket : m_aBuckets)
		{
			const auto *pSources = Bucket.Read();
			if(!pSources)
				continue;
			for(const auto &[Key, Source] : *pSources)
			{
				Writer.WriteAttribute(Key.c_str());
				Writer.WriteStrValue(SkinSourceName(Source));
			}
		}
		Writer.EndObject();
		Writer.EndObject();
		Written = Writer.Finish();
	}
	if(!Written)
	{
		pStorage->RemoveFile(aTemp, IStorage::TYPE_SAVE);
		return false;
	}

	char aBackup[IO_MAX_PATH_LENGTH];
	if(!IStorage::ReplaceFileSafely(pStorage, aTemp, FILE, aBackup, sizeof(aBackup)))
	{
		pStorage->RemoveFile(aTemp, IStorage::TYPE_SAVE);
		return false;
	}
	m_Dirty = false;
	return true;
}

void CSkinSourceRegistry::Clear()
{
	m_aBuckets = {};
	++m_Revision;
	m_Dirty = true;
}

bool CSkinSourceRegistry::Empty() const
{
	for(const auto &Bucket : m_aBuckets)
		if(Bucket.Read() && !Bucket.Read()->empty())
			return false;
	return true;
}

std::optional<ESkinSource> CSkinSourceRegistry::Find(const char *pName) const
{
	if(pName == nullptr)
		return std::nullopt;
	char aLower[256];
	const auto Key = CSkinNameIndex::WriteKey(pName, aLower);
	const auto *pSources = m_aBuckets[SkinShardHash(Key) % m_aBuckets.size()].Read();
	if(!pSources)
		return std::nullopt;
	const auto It = pSources->find(Key);
	return It == pSources->end() ? std::nullopt : std::make_optional(It->second);
}

bool CSkinSourceRegistry::Set(const char *pName, ESkinSource Source)
{
	if(pName == nullptr || pName[0] == '\0' || Source == ESkinSource::UNKNOWN || Source == ESkinSource::LOCAL)
		return false;
	std::string Key = CSkinNameIndex::Key(pName);
	auto &Bucket = m_aBuckets[SkinShardHash(Key) % m_aBuckets.size()];
	if(const auto *pSources = Bucket.Read())
	{
		const auto It = pSources->find(Key);
		if(It != pSources->end() && It->second == Source)
			return false;
	}
	Bucket.Edit()[std::move(Key)] = Source;
	++m_Revision;
	m_Dirty = true;
	return true;
}

CSkinSourceSaveJob::CSkinSourceSaveJob(IStorage *pStorage, CSkinSourceRegistry &Registry) :
	IJob(EPriority::BACKGROUND),
	m_pStorage(pStorage),
	m_Snapshot(Registry.Snapshot()),
	m_Revision(Registry.m_Revision)
{
}

void CSkinSourceSaveJob::Run()
{
	m_Saved = m_Snapshot.Save(m_pStorage);
	m_Snapshot = {};
}

void CSkinSourceSaveJob::Acknowledge(CSkinSourceRegistry &Registry) const
{
	// 保存期间可能已有新的下载完成，旧快照只能确认自己对应的修订。
	if(Saved() && Registry.m_Revision == m_Revision)
		Registry.m_Dirty = false;
}
