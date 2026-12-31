#include "rank_ghost.h"

#include "ghost_team_metadata.h"
#include "media_paths.h"
#include "rank_demo_cache.h"
#include "rank_demo_manifest.h"
#include "rank_ghost_parse.h"

#include <base/log.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/client/ghost.h>
#include <engine/engine.h>
#include <engine/graphics.h>
#include <engine/http_response_validation.h>
#include <engine/map.h>
#include <engine/message.h>
#include <engine/shared/compression.h>
#include <engine/shared/demo_output.h>
#include <engine/shared/json.h>
#include <engine/shared/network.h>
#include <engine/shared/protocol_ex.h>
#include <engine/shared/snapshot.h>
#include <engine/storage.h>

#include <generated/protocol.h>
#include <generated/protocol7.h>

#include <game/client/QmUi/QmToast.h>
#include <game/client/components/effects.h>
#include <game/client/components/ghost.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/world_event_gate.h>
#include <game/client/components/sounds.h>
#include <game/client/gameclient.h>
#include <game/gamecore.h>
#include <game/localization.h>
#include <game/mapitems.h>

#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <new>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{
	constexpr int64_t MANIFEST_CACHE_TTL_SECONDS = 300;

	// 缓存枚举与浏览器复用判定放在 rank_demo_cache.h：只依赖存储，可被集成测试直接调用
	using qmclient::rank_demo::FindBrowserDownloadedDemo;
	using qmclient::rank_demo::ListCacheFiles;
	using qmclient::rank_demo::SCacheNameTime;

	// 生成用于缓存文件的名称：去掉服务端的 .gz 后缀并清理非法字符。
	// 服务端文件名本身是 uuid-hash.demo.gz 形式，这里只做防御性处理。
	void MakeSafeCacheName(const char *pRawName, char *pOut, int OutSize)
	{
		std::string Name = pRawName != nullptr ? pRawName : "";
		if(Name.size() > 3 && Name.compare(Name.size() - 3, 3, ".gz") == 0)
			Name.resize(Name.size() - 3);
		// 去掉已带的 .demo 后缀，后续统一追加，避免出现 .demo.demo
		if(Name.size() > 5 && Name.compare(Name.size() - 5, 5, ".demo") == 0)
			Name.resize(Name.size() - 5);
		str_copy(pOut, Name.c_str(), OutSize);
		str_sanitize_filename(pOut);
	}

	// ===== 缓存身份 =====
	// manifest 会为同一 demo 中的每名成员各生成一条记录，uuid 不同但内容相同；
	// 不同 demo 也可能共享地图、名次、模式和成绩。缓存身份必须使用完整 demo 名，
	// 既合并同一场次的多条记录，又绝不把另一场回放当成当前条目。
	void EntryCacheIdentity(const qmclient::rank_demo::SEntry &Entry, char *pOut, size_t OutSize)
	{
		const std::string Identity = qmclient::rank_demo::RankGhostDemoIdentity(Entry);
		str_copy(pOut, Identity.c_str(), OutSize);
	}

	// 新命名的缓存：文件名带 _solo_ / _team_ 段；不匹配的旧命名 ghost
	// 全部是解析缺陷修复前的产物（位置字段错乱、开火特效异常），直接清理。
	bool IsNamedRankCache(const char *pName)
	{
		return str_find(pName, "_solo_") != nullptr || str_find(pName, "_team_") != nullptr;
	}

	// 文件名就是完整缓存身份；同名文件才是同一场次，不能按地图/成绩前缀合并。
	bool EntryCacheKeyFromName(const char *pName, char *pKey, size_t KeySize)
	{
		if(pName == nullptr || pName[0] == '\0' || static_cast<size_t>(str_length(pName)) >= KeySize)
			return false;
		str_copy(pKey, pName, KeySize);
		return true;
	}

	// 迁移完成后清理空的遗留目录（demos/rank_ghost），避免 demo 浏览器残留无效入口；
	// RemoveFolder 是非递归删除，目录仍有其他文件时失败并静默跳过
	void RemoveLegacyDemoDirIfEmpty(IStorage *pStorage, const char *pDir)
	{
		if(!pStorage->FolderExists(pDir, IStorage::TYPE_SAVE))
			return;
		if(!ListCacheFiles(pStorage, pDir, ".demo").empty())
			return;
		pStorage->RemoveFolder(pDir, IStorage::TYPE_SAVE);
	}

	// 清理 rank 缓存目录：
	//  - ghosts/rank_ghost 里旧命名的 .gho 全部删除（demo 目录的旧命名仍有效，保留）；
	//  - 完全同名的多份缓存只保留最新一份。
	void PruneRankGhostCaches(IStorage *pStorage, const char *pGhostDir, const char *pDemoDir)
	{
		std::vector<std::string> vRemove;
		auto RemoveOlderDuplicates = [&vRemove, pStorage](const char *pDir, const char *pSuffix, bool DeleteUnnamed) {
			const std::vector<SCacheNameTime> vFiles = ListCacheFiles(pStorage, pDir, pSuffix);
			std::map<std::string, SCacheNameTime> BestByPrefix;
			for(const SCacheNameTime &File : vFiles)
			{
				const bool Named = IsNamedRankCache(File.m_Name.c_str());
				if(!Named && DeleteUnnamed)
				{
					char aPath[IO_MAX_PATH_LENGTH];
					str_format(aPath, sizeof(aPath), "%s/%s", pDir, File.m_Name.c_str());
					vRemove.push_back(aPath);
					continue;
				}
				if(!Named)
					continue;
				char aKey[128];
				if(!EntryCacheKeyFromName(File.m_Name.c_str(), aKey, sizeof(aKey)))
					continue;
				auto It = BestByPrefix.find(aKey);
				if(It == BestByPrefix.end())
				{
					BestByPrefix.emplace(aKey, File);
					continue;
				}
				char aPath[IO_MAX_PATH_LENGTH];
				if(File.m_Modified > It->second.m_Modified)
				{
					str_format(aPath, sizeof(aPath), "%s/%s", pDir, It->second.m_Name.c_str());
					It->second = File;
				}
				else
				{
					str_format(aPath, sizeof(aPath), "%s/%s", pDir, File.m_Name.c_str());
				}
				vRemove.push_back(aPath);
			}
		};
		RemoveOlderDuplicates(pGhostDir, ".gho", true);
		RemoveOlderDuplicates(pDemoDir, ".demo", false);
		for(const std::string &Path : vRemove)
			pStorage->RemoveFile(Path.c_str(), IStorage::TYPE_SAVE);
	}

	// 旧 demo 内容有效：搬到新目录复用（新命名优先，其次旧 uuid 命名）
	void MigrateLegacyDemos(IStorage *pStorage, const char *pNewDemoPath, const char *pOldNamedPath, const char *pLegacyNamedPath)
	{
		if(pStorage->FileExists(pNewDemoPath, IStorage::TYPE_SAVE))
			return;
		if(pStorage->FileExists(pOldNamedPath, IStorage::TYPE_SAVE))
			pStorage->RenameFile(pOldNamedPath, pNewDemoPath, IStorage::TYPE_SAVE);
		else if(pStorage->FileExists(pLegacyNamedPath, IStorage::TYPE_SAVE))
			pStorage->RenameFile(pLegacyNamedPath, pNewDemoPath, IStorage::TYPE_SAVE);
	}

	// 条目对应的 ghost 缓存是否存在（单文件或同前缀多轨目录）
	bool GhostCacheExists(IStorage *pStorage, const char *pGhostPath)
	{
		if(pStorage->FileExists(pGhostPath, IStorage::TYPE_SAVE))
			return true;
		char aGroupDir[IO_MAX_PATH_LENGTH];
		str_copy(aGroupDir, pGhostPath, sizeof(aGroupDir));
		const size_t Len = str_length(aGroupDir);
		if(Len > 4 && str_endswith(aGroupDir, ".gho"))
			aGroupDir[Len - 4] = '\0';
		return pStorage->FolderExists(aGroupDir, IStorage::TYPE_SAVE) && !ListCacheFiles(pStorage, aGroupDir, ".gho").empty();
	}

	void RemoveGhostCacheFiles(IStorage *pStorage, const char *pGhostPath)
	{
		char aGroupDir[IO_MAX_PATH_LENGTH];
		str_copy(aGroupDir, pGhostPath, sizeof(aGroupDir));
		const size_t Len = str_length(aGroupDir);
		if(Len > 4 && str_endswith(aGroupDir, ".gho"))
			aGroupDir[Len - 4] = '\0';
		if(pStorage->FolderExists(aGroupDir, IStorage::TYPE_SAVE))
		{
			for(const SCacheNameTime &File : ListCacheFiles(pStorage, aGroupDir, ".gho"))
			{
				char aPath[IO_MAX_PATH_LENGTH];
				str_format(aPath, sizeof(aPath), "%s/%s", aGroupDir, File.m_Name.c_str());
				pStorage->RemoveFile(aPath, IStorage::TYPE_SAVE);
			}
			char aTeamPath[IO_MAX_PATH_LENGTH];
			str_format(aTeamPath, sizeof(aTeamPath), "%s/%s", aGroupDir, QmGhostTeamMetadataName());
			pStorage->RemoveFile(aTeamPath, IStorage::TYPE_SAVE);
		}
		pStorage->RemoveFile(pGhostPath, IStorage::TYPE_SAVE);
		pStorage->RemoveFile(QmGhostTeamMetadataForSingleFile(pGhostPath).c_str(), IStorage::TYPE_SAVE);
	}

} // namespace

// 影子文件解压、轨迹预处理和查看时间线读取放到后台工作线程；
// 主线程只把准备好的 CGhostItem 发布到槽位并应用时间线。
class CQmRankGhostFileLoadJob final : public IJob
{
public:
	struct STrack
	{
		std::string m_Path;
		CGhost::CGhostItem m_Item;
	};

private:
	IStorage *m_pStorage;
	char m_aGhostStoragePath[IO_MAX_PATH_LENGTH] = "";
	char m_aGroupDir[IO_MAX_PATH_LENGTH] = "";
	char m_aMapName[64] = "";
	SHA256_DIGEST m_MapSha{};
	unsigned m_MapCrc = 0;
	bool m_Group = false;
	bool m_AnyTarget = false;
	int m_ReadFailed = 0;
	std::vector<std::unique_ptr<STrack>> m_vTracks;
	std::vector<SGhostTeamEntry> m_vTeams;
	bool m_HaveTimeline = false;
	qmclient::rank_ghost::SViewTimeline m_Timeline;

	void LoadTimeline()
	{
		char aPath[IO_MAX_PATH_LENGTH];
		if(!qmclient::rank_ghost::ViewTimelinePathFor(m_pStorage, m_aGhostStoragePath, aPath, sizeof(aPath)))
			return;
		IOHANDLE File = m_pStorage->OpenFile(aPath, IOFLAG_READ, IStorage::TYPE_SAVE);
		if(File == nullptr)
			return;
		m_HaveTimeline = qmclient::rank_ghost::ReadViewTimeline(File, m_Timeline);
		io_close(File);
		if(m_HaveTimeline)
			log_info("rank_ghost", "view timeline loaded: %d events, %d switch states, %d messages ('%s')",
				(int)m_Timeline.m_vEvents.size(), (int)m_Timeline.m_vSwitchStates.size(), (int)m_Timeline.m_vMessages.size(), aPath);
		else
			log_error("rank_ghost", "failed to read view timeline '%s'", aPath);
	}

	void Run() override
	{
		if(State() == STATE_ABORTED)
			return;
		str_copy(m_aGroupDir, m_aGhostStoragePath, sizeof(m_aGroupDir));
		const size_t Len = str_length(m_aGroupDir);
		if(Len > 4 && str_endswith(m_aGroupDir, ".gho"))
			m_aGroupDir[Len - 4] = '\0';
		const bool HasGroup = m_pStorage->FolderExists(m_aGroupDir, IStorage::TYPE_SAVE) && !qmclient::rank_demo::ListCacheFiles(m_pStorage, m_aGroupDir, ".gho").empty();
		if(HasGroup)
		{
			m_Group = true;
			m_AnyTarget = true;
			std::vector<qmclient::rank_demo::SCacheNameTime> vFiles = qmclient::rank_demo::ListCacheFiles(m_pStorage, m_aGroupDir, ".gho");
			std::sort(vFiles.begin(), vFiles.end(), [](const qmclient::rank_demo::SCacheNameTime &A, const qmclient::rank_demo::SCacheNameTime &B) {
				return str_comp(A.m_Name.c_str(), B.m_Name.c_str()) < 0;
			});
			for(const auto &File : vFiles)
			{
				if(State() == STATE_ABORTED)
					return;
				char aPath[IO_MAX_PATH_LENGTH];
				str_format(aPath, sizeof(aPath), "%s/%s", m_aGroupDir, File.m_Name.c_str());
				auto pTrack = std::make_unique<STrack>();
				pTrack->m_Path = aPath;
				if(CGhost::ReadTrackFile(m_pStorage, aPath, m_aMapName, m_MapSha, m_MapCrc, pTrack->m_Item))
					m_vTracks.push_back(std::move(pTrack));
				else
					m_ReadFailed++;
			}
			if(m_vTracks.empty())
				return;
			char aMetadataPath[IO_MAX_PATH_LENGTH];
			str_format(aMetadataPath, sizeof(aMetadataPath), "%s/%s", m_aGroupDir, QmGhostTeamMetadataName());
			QmReadGhostTeamMetadata(m_pStorage, aMetadataPath, m_vTeams);
		}
		else if(m_pStorage->FileExists(m_aGhostStoragePath, IStorage::TYPE_SAVE))
		{
			m_AnyTarget = true;
			auto pTrack = std::make_unique<STrack>();
			pTrack->m_Path = m_aGhostStoragePath;
			if(!CGhost::ReadTrackFile(m_pStorage, m_aGhostStoragePath, m_aMapName, m_MapSha, m_MapCrc, pTrack->m_Item))
				return;
			m_vTracks.push_back(std::move(pTrack));
			const std::string MetadataPath = QmGhostTeamMetadataForSingleFile(m_aGhostStoragePath);
			QmReadGhostTeamMetadata(m_pStorage, MetadataPath.c_str(), m_vTeams);
		}
		else
		{
			return;
		}
		LoadTimeline();
	}

public:
	CQmRankGhostFileLoadJob(IStorage *pStorage, const char *pGhostStoragePath, const char *pMapName, const SHA256_DIGEST &MapSha, unsigned MapCrc) :
		m_pStorage(pStorage),
		m_MapSha(MapSha),
		m_MapCrc(MapCrc)
	{
		Abortable(true);
		str_copy(m_aGhostStoragePath, pGhostStoragePath);
		str_copy(m_aMapName, pMapName);
	}

	bool AnyTarget() const { return m_AnyTarget; }
	bool Group() const { return m_Group; }
	bool HaveTimeline() const { return m_HaveTimeline; }
	int ReadFailed() const { return m_ReadFailed; }
	const char *GroupDir() const { return m_aGroupDir; }
	const std::vector<std::unique_ptr<STrack>> &Tracks() const { return m_vTracks; }
	const std::vector<SGhostTeamEntry> &Teams() const { return m_vTeams; }
	qmclient::rank_ghost::SViewTimeline TakeTimeline() { return std::move(m_Timeline); }
};

void CRankGhost::StartGhostTargetLoadAfterParse(const char *pOwner, int Tracks, int TimeMs, SRecordedWorld &&World)
{
	str_copy(m_aPendingGhostOwner, pOwner != nullptr ? pOwner : "", sizeof(m_aPendingGhostOwner));
	m_PendingGhostTracks = Tracks;
	m_PendingGhostTimeMs = TimeMs;
	m_PendingGhostWorld = std::move(World);
	StartGhostTargetLoad(EGhostLoadPurpose::AFTER_PARSE);
}

void CRankGhost::StartGhostTargetLoad(EGhostLoadPurpose Purpose)
{
	m_RecordedWorld = {};
	m_GhostLoadPurpose = Purpose;
	char aMapName[MAX_NAME_LENGTH] = "";
	SHA256_DIGEST MapSha{};
	unsigned MapCrc = 0;
	if(!QueryMapInfo(aMapName, sizeof(aMapName), MapSha, MapCrc))
	{
		CompleteGhostLoadResult(Purpose, false, false);
		return;
	}
	std::shared_ptr<CQmRankGhostFileLoadJob> pJob;
	try
	{
		pJob = std::make_shared<CQmRankGhostFileLoadJob>(Storage(), m_aGhostStoragePath, aMapName, MapSha, MapCrc);
	}
	catch(const std::bad_alloc &)
	{
		CompleteGhostLoadResult(Purpose, false, false);
		return;
	}
	if(!Engine()->TryAddJob(pJob))
	{
		CompleteGhostLoadResult(Purpose, false, false);
		return;
	}
	m_pGhostLoadJob = pJob;
	m_Stage = EStage::GHOST_LOADING;
}

void CRankGhost::UpdateGhostLoadStage()
{
	if(!m_pGhostLoadJob)
	{
		m_Stage = EStage::IDLE;
		return;
	}
	if(!m_pGhostLoadJob->Finished())
		return;
	auto pJob = std::static_pointer_cast<CQmRankGhostFileLoadJob>(m_pGhostLoadJob);
	m_pGhostLoadJob.reset();
	const EGhostLoadPurpose Purpose = m_GhostLoadPurpose;
	m_Stage = EStage::IDLE;
	bool TargetLoaded = false;
	bool HaveTimeline = false;
	if(pJob->State() == IJob::STATE_DONE && pJob->AnyTarget() && !pJob->Tracks().empty())
	{
		UnloadGhost();
		m_GhostTeamsByFile.clear();
		m_aLoadingGroupPrefix[0] = '\0';
		for(const SGhostTeamEntry &Entry : pJob->Teams())
			m_GhostTeamsByFile[Entry.m_Filename] = Entry.m_Team;
		if(pJob->Group())
		{
			str_format(m_aLoadingGroupPrefix, sizeof(m_aLoadingGroupPrefix), "%s/", pJob->GroupDir());
			const int FreeSlots = TestFreeGhostSlots();
			const bool Truncated = (int)pJob->Tracks().size() > FreeSlots;
			int Failed = pJob->ReadFailed();
			int Loaded = 0;
			for(const auto &pTrack : pJob->Tracks())
			{
				if(Loaded >= FreeSlots)
					break;
				const int Slot = PublishPreparedGhost(&pTrack->m_Item);
				if(Slot < 0)
				{
					Failed++;
					continue;
				}
				RegisterLoadedGhost(pTrack->m_Path.c_str(), Slot);
				Loaded++;
			}
			if(Loaded == 0)
			{
				m_aLoadingGroupPrefix[0] = '\0';
				m_GhostTeamsByFile.clear();
			}
			else
			{
				if(Truncated)
					Echo(Localize("Rank ghost: some tees were not loaded (not enough ghost slots)"));
				if(Failed > 0)
				{
					char aBuf[128];
					str_format(aBuf, sizeof(aBuf), Localize("Rank ghost: %d tees could not be loaded"), Failed);
					Echo(aBuf);
				}
				log_info("rank_ghost", "ghost group loaded: %d tracks from '%s'", Loaded, pJob->GroupDir());
				AfterGhostLoaded();
				TargetLoaded = true;
			}
		}
		else
		{
			const auto &pTrack = pJob->Tracks().front();
			const int Slot = PublishPreparedGhost(&pTrack->m_Item);
			if(Slot >= 0)
			{
				RegisterLoadedGhost(pTrack->m_Path.c_str(), Slot);
				AfterGhostLoaded();
				TargetLoaded = true;
			}
		}
		if(TargetLoaded)
		{
			m_vViewEvents.clear();
			m_vViewSwitchStates.clear();
			m_vViewMessages.clear();
			m_ViewEventCursor = 0;
			m_ViewMessageCursor = 0;
			m_ViewAppliedSwitch = -1;
			m_ViewLastTick = -1;
			if(pJob->HaveTimeline())
			{
				qmclient::rank_ghost::SViewTimeline Timeline = pJob->TakeTimeline();
				m_vViewEvents = std::move(Timeline.m_vEvents);
				m_vViewSwitchStates = std::move(Timeline.m_vSwitchStates);
				m_vViewMessages = std::move(Timeline.m_vMessages);
				if(!m_vViewSwitchStates.empty())
				{
					const int FallbackTeam = m_vViewSwitchStates.front().m_Team;
					if(FallbackTeam >= TEAM_FLOCK && FallbackTeam < NUM_DDRACE_TEAMS)
						for(int &Team : m_vLoadedGhostTeams)
							if(Team < TEAM_FLOCK)
								Team = FallbackTeam;
				}
				HaveTimeline = true;
			}
		}
	}
	CompleteGhostLoadResult(Purpose, TargetLoaded, HaveTimeline);
}

void CRankGhost::CompleteGhostLoadResult(EGhostLoadPurpose Purpose, bool TargetLoaded, bool HaveTimeline)
{
	switch(Purpose)
	{
	case EGhostLoadPurpose::LOOKUP:
		if(TargetLoaded)
		{
			NotifyLoaded(m_ActiveEntry.m_Names.c_str(), m_ActiveEntry.m_Time.c_str());
			if(!HaveTimeline || (IsViewModeActive() && m_RecordedWorld.m_vFrames.empty()))
				KickViewTimelineRebuild();
			return;
		}
		if(Client()->GetCurrentMap()[0] != '\0' && str_comp_nocase(Client()->GetCurrentMap(), m_ActiveEntry.m_Map.c_str()) == 0)
		{
			RemoveGhostCacheFiles(Storage(), m_aGhostStoragePath);
			if(Storage()->FileExists(m_aDemoStoragePath, IStorage::TYPE_SAVE))
				StartParse();
			else
				StartDemoFetch();
		}
		else
		{
			m_RetryLoadPending = true;
			m_RetryLoadDeadline = time_get() + time_freq() * 30;
			m_RetryLoadNextAttempt = time_get() + time_freq() / 2;
			ClearPendingRequest();
			m_PendingNotify = Localize("Rank ghost: replay converted, waiting for the map to load ...");
		}
		break;
	case EGhostLoadPurpose::RETRY:
		if(TargetLoaded)
		{
			m_RetryLoadPending = false;
			NotifyLoaded(m_ActiveEntry.m_Names.c_str(), m_ActiveEntry.m_Time.c_str());
			if(!HaveTimeline || (IsViewModeActive() && m_RecordedWorld.m_vFrames.empty()))
				KickViewTimelineRebuild();
			return;
		}
		RemoveGhostCacheFiles(Storage(), m_aGhostStoragePath);
		m_RetryLoadPending = false;
		m_RetryLoadDeadline = 0;
		m_RetryLoadNextAttempt = 0;
		if(Storage()->FileExists(m_aDemoStoragePath, IStorage::TYPE_SAVE))
			StartParse();
		else
			StartDemoFetch();
		break;
	case EGhostLoadPurpose::AFTER_PARSE:
		if(TargetLoaded)
		{
			m_RecordedWorld = std::move(m_PendingGhostWorld);
			m_PendingGhostWorld = {};
			log_info("rank_ghost", "ghost loaded: %d tracks, %d ms", m_PendingGhostTracks, m_PendingGhostTimeMs);
			char aName[MAX_NAME_LENGTH];
			str_copy(aName, m_aPendingGhostOwner, sizeof(aName));
			if(aName[0] == '\0')
				str_copy(aName, m_ActiveEntry.m_Names.c_str(), sizeof(aName));
			char aTime[32];
			str_format(aTime, sizeof(aTime), "%.2f", m_PendingGhostTimeMs / 1000.0f);
			if(!m_pLoadedImport)
				NotifyLoaded(aName, aTime);
			return;
		}
		m_PendingGhostWorld = {};
		{
			const std::string &TargetMap = !m_PendingMap.empty() ? m_PendingMap : m_ActiveEntry.m_Map;
			if(!m_pImport && (Client()->GetCurrentMap()[0] == '\0' || str_comp_nocase(Client()->GetCurrentMap(), TargetMap.c_str()) != 0))
			{
				m_RetryLoadPending = true;
				m_RetryLoadDeadline = time_get() + time_freq() * 30;
				m_RetryLoadNextAttempt = time_get() + time_freq() / 2;
				m_PendingNotify = Localize("Rank ghost: replay converted, waiting for the map to load ...");
				return;
			}
			log_error("rank_ghost", "ghost written but loading failed (map is loaded)");
			Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: failed to load the generated ghost (join the map first)"));
		}
		break;
	}
}

// 源文件始终只读。目录由本任务独占，释放时只清理本次生成的固定文件名。
struct CRankGhost::SDemoImport
{
	std::unique_ptr<void, decltype(&io_close)> m_pSource{nullptr, io_close};
	std::unique_ptr<void, decltype(&io_close)> m_pCopy{nullptr, io_close};
	int64_t m_Remaining = 0;
	bool m_LiveRecording = false;
	std::string m_Directory;

	bool Prepare(IStorage &Storage, IClient &Client, const char *pFilename, int StorageType)
	{
		if(!pFilename || !str_endswith_nocase(pFilename, ".demo") || str_length(pFilename) >= IO_MAX_PATH_LENGTH)
			return false;
		char aSource[IO_MAX_PATH_LENGTH];
		m_pSource.reset(Storage.OpenFile(pFilename, IOFLAG_READ, StorageType, aSource, sizeof(aSource)));
		if(!m_pSource)
			return false;
		// 同一录制可从保存目录、链接目录或绝对路径打开。只刷新对应录制器，随后固定读取长度。
		for(int Index = 0; Index < RECORDER_MAX; ++Index)
		{
			IDemoRecorder *pRecorder = Client.DemoRecorder(Index);
			if(!pRecorder || !pRecorder->IsRecording())
				continue;
			char aRecording[IO_MAX_PATH_LENGTH];
			Storage.GetCompletePath(IStorage::TYPE_SAVE_OR_ABSOLUTE, pRecorder->CurrentFilename(), aRecording, sizeof(aRecording));
			std::error_code Error;
			if(!std::filesystem::equivalent(fs_path_from_utf8(aSource), fs_path_from_utf8(aRecording), Error))
				continue;
			if(!pRecorder->FlushForPlayback())
				return false;
			m_LiveRecording = true;
			break;
		}
		m_Remaining = io_length(m_pSource.get());
		if(m_Remaining <= 0 || !qm_storage::EnsureFolder(&Storage, RANK1_ROOT))
			return false;

		static std::atomic<uint64_t> s_Sequence{0};
		for(int Attempt = 0; Attempt < 64; ++Attempt)
		{
			char aPath[IO_MAX_PATH_LENGTH];
			str_format(aPath, sizeof(aPath), "%s/import-%d-%llu", RANK1_ROOT, pid(), static_cast<unsigned long long>(s_Sequence.fetch_add(1)));
			std::string Absolute;
			if(!demo_output::Resolve(Storage, aPath, Absolute) || Absolute.size() + 64 >= IO_MAX_PATH_LENGTH)
				return false;
			const auto Result = demo_output::COperations().CreateDirectory(Absolute.c_str());
			if(Result == demo_output::COperations::ECreate::EXISTS)
				continue;
			if(Result != demo_output::COperations::ECreate::CREATED)
				return false;
			m_Directory = aPath;
			m_pStorage = &Storage;
			m_pCopy.reset(Storage.OpenFile((m_Directory + "/source.demo").c_str(), IOFLAG_WRITE, IStorage::TYPE_SAVE));
			return m_pCopy != nullptr;
		}
		return false;
	}

	bool CopyBlock()
	{
		unsigned char aBuffer[64 * 1024];
		const unsigned Bytes = static_cast<unsigned>(std::min<int64_t>(sizeof(aBuffer), m_Remaining));
		if(io_read(m_pSource.get(), aBuffer, Bytes) != Bytes || io_write(m_pCopy.get(), aBuffer, Bytes) != Bytes)
			return false;
		m_Remaining -= Bytes;
		if(m_Remaining > 0)
			return true;
		const bool Complete = (m_LiveRecording || io_read(m_pSource.get(), aBuffer, 1) == 0) && !io_error(m_pSource.get()) && !io_error(m_pCopy.get());
		m_pSource.reset();
		return io_close(m_pCopy.release()) == 0 && Complete;
	}

	~SDemoImport()
	{
		if(!m_pStorage)
			return;
		m_pCopy.reset();
		const std::string Base = m_Directory + "/tracks";
		RemoveGhostCacheFiles(m_pStorage, (Base + ".gho").c_str());
		m_pStorage->RemoveFile((Base + ".qmevt").c_str(), IStorage::TYPE_SAVE);
		m_pStorage->RemoveFile((Base + "/events.qmevt").c_str(), IStorage::TYPE_SAVE);
		m_pStorage->RemoveFolder(Base.c_str(), IStorage::TYPE_SAVE);
		m_pStorage->RemoveFile((m_Directory + "/source.demo").c_str(), IStorage::TYPE_SAVE);
		m_pStorage->RemoveFolder(m_Directory.c_str(), IStorage::TYPE_SAVE);
	}

private:
	IStorage *m_pStorage = nullptr;
};

void CRankGhost::ImportDemo(const char *pFilename, int StorageType)
{
	if(IsBusy() || m_UnloadPending || m_RetryLoadPending)
	{
		Echo(Localize("Loading Demo"));
		return;
	}
	if(Client()->State() != IClient::STATE_ONLINE)
	{
		Echo(Localize("Error playing demo"));
		return;
	}
	auto pImport = std::make_shared<SDemoImport>();
	if(!pImport->Prepare(*Storage(), *Client(), pFilename, StorageType))
	{
		char aError[IO_MAX_PATH_LENGTH + 128];
		str_format(aError, sizeof(aError), Localize("Failed to open file '%s'.", "Editor"), pFilename);
		Echo(aError);
		return;
	}
	m_pImport = std::move(pImport);
	m_Stage = EStage::COPY_DEMO;
	ClearPendingRequest();
	m_PendingMode = EPendingMode::GHOST;
	m_PendingView = true;
}

void CRankGhost::UpdateImport()
{
	const auto Deadline = time_get_nanoseconds() + std::chrono::milliseconds(2);
	do
	{
		if(!m_pImport->CopyBlock())
		{
			Fail(Localize("Error playing demo"));
			return;
		}
	} while(m_pImport->m_Remaining && time_get_nanoseconds() < Deadline);
	if(m_pImport->m_Remaining)
		return;

	m_ActiveEntry = {};
	m_ActiveEntry.m_Map = Client()->GetCurrentMap();
	m_ActiveEntry.m_Names = "Tee 0";
	str_format(m_aDemoStoragePath, sizeof(m_aDemoStoragePath), "%s/source.demo", m_pImport->m_Directory.c_str());
	str_format(m_aGhostStoragePath, sizeof(m_aGhostStoragePath), "%s/tracks.gho", m_pImport->m_Directory.c_str());
	StartParse();
}

IStorage *CRankGhost::Storage() const
{
	return m_pTestHooks && m_pTestHooks->m_pStorage ? m_pTestHooks->m_pStorage : CComponentInterfaces::Storage();
}

IHttp *CRankGhost::Http() const
{
	return m_pTestHooks && m_pTestHooks->m_pHttp ? m_pTestHooks->m_pHttp : CComponentInterfaces::Http();
}

IEngine *CRankGhost::Engine() const
{
	return m_pTestHooks && m_pTestHooks->m_pEngine ? m_pTestHooks->m_pEngine : CComponentInterfaces::Engine();
}

IClient *CRankGhost::Client() const
{
	return m_pTestHooks && m_pTestHooks->m_pClient ? m_pTestHooks->m_pClient : CComponentInterfaces::Client();
}

std::unique_ptr<IHttpRequest> CRankGhost::CreateRequest(int Kind, const char *pUrl, const char *pFile)
{
	if(m_pTestHooks && m_pTestHooks->m_pCreateRequest)
		return m_pTestHooks->m_pCreateRequest(m_pTestHooks->m_pUser, Kind, pUrl, pFile);
	switch(Kind)
	{
	case RANK_GHOST_TEST_REQUEST_HEAD:
		return HttpHead(pUrl);
	case RANK_GHOST_TEST_REQUEST_GET_BOTH:
		return HttpGetBoth(pUrl, Storage(), pFile, IStorage::TYPE_SAVE);
	case RANK_GHOST_TEST_REQUEST_GET_FILE:
		return HttpGetFile(pUrl, Storage(), pFile, IStorage::TYPE_SAVE);
	default:
		return nullptr;
	}
}

void CRankGhost::ShowToast(EQmToastKind Kind, const char *pMessage)
{
	if(m_pTestHooks && m_pTestHooks->m_pToast)
	{
		m_pTestHooks->m_pToast(m_pTestHooks->m_pUser, static_cast<int>(Kind), pMessage);
		return;
	}
	qm_ui::Toast(Kind, pMessage);
}

bool CRankGhost::QueryMapInfo(char *pName, size_t NameSize, SHA256_DIGEST &Sha, unsigned &Crc) const
{
	if(m_pTestHooks && m_pTestHooks->m_pGetMapInfo)
		return m_pTestHooks->m_pGetMapInfo(m_pTestHooks->m_pUser, pName, NameSize, &Sha, &Crc);
	const auto *pMap = GameClient()->Map();
	if(pMap == nullptr)
		return false;
	str_copy(pName, Client()->GetCurrentMap(), NameSize);
	Sha = pMap->Sha256();
	Crc = pMap->Crc();
	return true;
}

int CRankGhost::TestFreeGhostSlots() const
{
	if(m_pTestHooks && m_pTestHooks->m_pFreeGhostSlots)
		return m_pTestHooks->m_pFreeGhostSlots(m_pTestHooks->m_pUser);
	return GameClient()->m_Ghost.FreeSlots();
}

int CRankGhost::PublishPreparedGhost(void *pItem)
{
	if(m_pTestHooks && m_pTestHooks->m_pPublishGhost)
		return m_pTestHooks->m_pPublishGhost(m_pTestHooks->m_pUser, pItem);
	return GameClient()->m_Ghost.PublishPreparedTrack(*static_cast<CGhost::CGhostItem *>(pItem));
}

void CRankGhost::UnloadGhostSlot(int Slot)
{
	if(m_pTestHooks && m_pTestHooks->m_pUnloadGhost)
	{
		m_pTestHooks->m_pUnloadGhost(m_pTestHooks->m_pUser, Slot);
		return;
	}
	GameClient()->m_Ghost.Unload(Slot);
}

void CRankGhost::StartRenderGhost(int Tick)
{
	if(m_pTestHooks && m_pTestHooks->m_pStartRenderGhost)
	{
		m_pTestHooks->m_pStartRenderGhost(m_pTestHooks->m_pUser, Tick);
		return;
	}
	GameClient()->m_Ghost.StartRender(Tick);
}

int CRankGhost::LastRaceTick() const
{
	if(m_pTestHooks && m_pTestHooks->m_pLastRaceTick)
		return m_pTestHooks->m_pLastRaceTick(m_pTestHooks->m_pUser);
	return GameClient()->LastRaceTick();
}

CRankGhost::CRankGhost() = default;

CRankGhost::~CRankGhost()
{
	AbortFetchJobs();
	if(m_pParse)
		m_pParse->Abort();
}

void CRankGhost::RequestCurrentMapGhost(int Rank)
{
	StartLookup(nullptr, Rank);
}

void CRankGhost::OnConsoleInit()
{
	Console()->Register("qm_rank_ghost", "?s[map] ?i[rank]", CFGFLAG_CLIENT, ConRankGhost, this,
		"Load the official rank replay of a map as a ghost (default: current map, rank 1)");
	Console()->Register("qm_rank_ghost_off", "", CFGFLAG_CLIENT, ConRankGhostOff, this, "Unload the rank ghost");
	Console()->Register("qm_rank_ghost_view", "?r[demo]", CFGFLAG_CLIENT, ConRankGhostView, this,
		"Toggle ghost view mode or import a local demo for the current map");
}

void CRankGhost::ConRankGhost(IConsole::IResult *pResult, void *pUserData)
{
	CRankGhost *pSelf = (CRankGhost *)pUserData;
	const char *pMap = pResult->NumArguments() > 0 ? pResult->GetString(0) : nullptr;
	const int Rank = pResult->NumArguments() > 1 ? pResult->GetInteger(1) : 1;
	pSelf->StartLookup(pMap, Rank);
}

void CRankGhost::ConRankGhostOff(IConsole::IResult *pResult, void *pUserData)
{
	CRankGhost *pSelf = (CRankGhost *)pUserData;
	pSelf->m_UnloadPending = true;
}

void CRankGhost::ConRankGhostView(IConsole::IResult *pResult, void *pUserData)
{
	CRankGhost *pSelf = (CRankGhost *)pUserData;
	if(pResult->NumArguments())
		pSelf->ImportDemo(pResult->GetString(0));
	else if(pSelf->m_ViewMode)
		pSelf->ViewStop();
	else if(!pSelf->m_vLoadedSlots.empty())
		pSelf->EnterViewMode();
	else
		pSelf->Echo(Localize("Rank ghost: load a ghost first (Map replays or qm_rank_ghost)"));
}

void CRankGhost::Echo(const char *pMessage) const
{
	if(pMessage == nullptr || pMessage[0] == '\0')
		return;
	if(m_pTestHooks && m_pTestHooks->m_pEcho)
	{
		m_pTestHooks->m_pEcho(m_pTestHooks->m_pUser, pMessage);
		return;
	}
	GameClient()->m_Chat.Echo(pMessage);
}

void CRankGhost::Fail(const char *pDownloadMessage, const char *pGhostMessage)
{
	Fail(m_PendingMode == EPendingMode::DEMO_ONLY ? pDownloadMessage : pGhostMessage);
}

void CRankGhost::Fail(const char *pMessage)
{
	log_error("rank_ghost", "%s", pMessage != nullptr ? pMessage : "unknown error");
	Echo(pMessage);
	// 地图回放页的“下载回放”在菜单内触发，聊天区被菜单挡住；失败必须同时给出可见提示。
	// 只有确实有待执行目标时才提示：后台清单预热沿用了上一次请求的模式，不能弹给玩家。
	const bool UserFacingDownload = m_PendingMode == EPendingMode::DEMO_ONLY &&
					(!m_PendingMap.empty() || !m_PendingDemo.empty());
	if((UserFacingDownload || m_pImport || m_RunSwitch) && pMessage != nullptr)
		ShowToast(EQmToastKind::FAILED, pMessage);
	// 任务失败后不应再自动进入查看模式；等待清单的排队请求也一并取消
	m_PendingView = false;
	m_StartPending = false;
	ClearPendingRequest();
	AbortTask();
}

void CRankGhost::AbortTask()
{
	if(m_RunSwitch)
	{
		m_RunSwitch.reset();
		m_StartPending = false;
		m_PendingView = false;
		m_RetryLoadPending = false;
		ClearPendingRequest();
	}
	AbortFetchJobs();
	if(m_pGhostLoadJob)
	{
		m_pGhostLoadJob->Abort();
		m_pGhostLoadJob.reset();
	}
	if(m_pDemoRequest)
	{
		m_pDemoRequest->Abort();
		m_pDemoRequest = nullptr;
	}
	if(m_pParse)
		m_pParse->Abort();
	m_pParse.reset();
	m_PreparedMetadata.reset();
	m_pImport.reset();
	m_Stage = EStage::IDLE;
	// 时间线补齐被中断时必须清掉标记，否则下一次正常解析会误跳过影子写出
	m_EventRebuildOnly = false;
}

// 请求到达终态后清空目标：否则下一次清单刷新会把上次请求当成新请求重放。
void CRankGhost::ClearPendingRequest()
{
	m_PendingMap.clear();
	m_PendingDemo.clear();
}

void CRankGhost::OnUpdate()
{
	if(!m_PendingNotify.empty())
	{
		Echo(m_PendingNotify.c_str());
		m_PendingNotify.clear();
	}

	// 清单缓存与后台校验独立于主任务状态机：磁盘缓存先立即可查，网络只在后台校验更新。
	UpdateManifest();

	if(m_UnloadPending)
	{
		m_UnloadPending = false;
		m_StartPending = false;
		m_PendingView = false;
		m_RetryLoadPending = false;
		m_RetryLoadDeadline = 0;
		m_RetryLoadNextAttempt = 0;
		const bool LocalReplay = m_pImport || m_pLoadedImport;
		if(m_Stage != EStage::IDLE || m_RunSwitch)
			AbortTask();
		UnloadGhost();
		if(!LocalReplay)
			Echo(Localize("Rank ghost unloaded"));
	}

	if(m_StartPending)
	{
		if(m_ManifestLoaded && m_Stage == EStage::IDLE)
		{
			m_StartPending = false;
			LookupInManifest();
			// 磁盘缓存可立即查询；过期时只在后台发 HEAD/GET 校验，不阻塞查表。
			EnsureManifest();
		}
		else
		{
			EnsureManifest();
			if(m_StartPending && !m_ManifestLoaded && m_ManifestFailed && !ManifestIOInProgress())
				Fail(Localize("Failed to fetch the replay list"));
		}
	}

	if(m_RetryLoadPending)
	{
		const int64_t Now = time_get();
		// 地图名匹配不代表地图数据已就绪，未加载完成时不尝试，
		// 避免把刚生成的有效 ghost 当作损坏文件删除
		const auto *pMap = GameClient()->Map();
		const bool MapReady = pMap != nullptr && pMap->IsLoaded();
		// 按 demo 名发起的请求没有登记地图名，改用条目自带的地图名
		const std::string &TargetMap = !m_PendingMap.empty() ? m_PendingMap : m_ActiveEntry.m_Map;
		if(MapReady && Client()->GetCurrentMap()[0] != '\0' && str_comp_nocase(Client()->GetCurrentMap(), TargetMap.c_str()) == 0 &&
			Now >= m_RetryLoadNextAttempt && m_Stage == EStage::IDLE && !m_pGhostLoadJob)
		{
			StartGhostTargetLoad(EGhostLoadPurpose::RETRY);
		}
		if(m_RetryLoadPending && Now >= m_RetryLoadDeadline)
		{
			m_RetryLoadPending = false;
			// 目标地图一直没来，查看意图也随之作废，否则下一次普通加载会误进查看模式。
			m_PendingView = false;
			m_PendingNotify = Localize("Rank ghost: timed out waiting for the map to load");
		}
	}

	AlignToCurrentRun();

	switch(m_Stage)
	{
	case EStage::IDLE:
		break;
	case EStage::COPY_DEMO:
		UpdateImport();
		break;
	case EStage::FETCH_DEMO:
	case EStage::FETCH_DEMO_ONLY:
		UpdateDemoStage();
		break;
	case EStage::PARSE:
		UpdateParseStage();
		break;
	case EStage::GHOST_LOADING:
		UpdateGhostLoadStage();
		break;
	default:
		break;
	}
	UpdateDemoDownloads();

	// 查看时间线必须在 Items 之前更新：Items 组件先于 RankGhost 渲染，
	// 否则拖动进度或切换开关后的首帧仍会使用上一帧的机关状态。
	if(IsViewModeActive())
		UpdateViewTimeline();
}

void CRankGhost::OnMapLoad()
{
	// CGhost::OnMapLoad 已先清空全部槽位并重建列表，旧 rank 槽位不再有效。
	OnGhostsUnloaded();
}

void CRankGhost::OnReset()
{
	CancelRunSwitch();
	m_LoadedRun.reset();
	m_LoadedMetadata.reset();
	// 换图/断线走的是这条路径而不是 ViewStop：查看会话、独立时钟与回放开关画布
	// 必须一起收尾，否则会留下残余会话（诊断 dump 里能看到 ViewSessionActive=1）。
	if(GameClient() != nullptr)
		EndViewSessionState();
	const bool KeepRetryLoad = m_RetryLoadPending && m_aGhostStoragePath[0] != '\0';
	// 跨图“查看回放”在下载或解析途中切图时同样不能丢：保留请求并在新地图上重新排队。
	// 普通影子加载没有跨图语义，仍按原行为中止，避免拿旧地图的影子去装新地图。
	const bool TaskActive = m_Stage != EStage::IDLE || m_StartPending;
	const bool HasPendingTarget = !m_PendingDemo.empty() || !m_PendingMap.empty();
	const bool ResumeTask = TaskActive && HasPendingTarget && m_PendingView;
	const bool KeepPendingView = m_PendingView && (ResumeTask || KeepRetryLoad);
	if(m_Stage != EStage::IDLE)
		AbortTask();
	m_StartPending = ResumeTask;
	m_RetryLoadPending = KeepRetryLoad;
	m_RetryLoadDeadline = KeepRetryLoad ? time_get() + time_freq() * 30 : 0;
	// 地图切换后稍等片刻再尝试加载，避开地图数据尚未就绪的窗口
	m_RetryLoadNextAttempt = KeepRetryLoad ? time_get() + time_freq() / 2 : 0;
	// 地图切换/断线会清空 CGhost 的全部槽位，这里同步失效本地记录，
	// 避免之后误卸载别的影子。
	m_pLoadedImport.reset();
	m_RecordedWorld = {};
	m_PendingGhostWorld = {};
	m_aLoadedReplayFilename[0] = '\0';
	m_vLoadedSlots.clear();
	m_vLoadedGhostPaths.clear();
	m_vLoadedGhostTeams.clear();
	m_GhostTeamsByFile.clear();
	m_aLoadingGroupPrefix[0] = '\0';
	m_PendingView = KeepPendingView;
	m_EventRebuildOnly = false;
	m_LastAlignedRaceTick = -1;
	m_ViewZoomPersonal = 0.0f;
	CancelDemoDownloads();
}

void CRankGhost::OnShutdown()
{
	// 停止接收后台结果。任务退出时自行关闭播放器并清理未发布的文件。
	if(m_StartPending || m_Stage != EStage::IDLE)
		AbortTask();
	m_StartPending = false;
	CancelManifestIO();
	CancelDemoDownloads();
	UnloadGhost();
}

void CRankGhost::OnRender()
{
	// 查看时间线已在 OnUpdate() 应用，渲染阶段不再推进游标。
}

void CRankGhost::StartLookup(const char *pMap, int Rank)
{
	if(m_Stage != EStage::IDLE || m_StartPending)
	{
		m_PendingNotify = Localize("Rank ghost: another task is already running");
		return;
	}

	char aMap[64] = "";
	if(pMap != nullptr && pMap[0] != '\0')
		str_copy(aMap, pMap);
	else
		str_copy(aMap, Client()->GetCurrentMap());

	if(aMap[0] == '\0')
	{
		m_PendingNotify = Localize("Rank ghost: specify a map name when not in a game");
		return;
	}

	// 新请求不能继承上一次等待地图加载的状态，否则地图切换后可能尝试加载旧影子。
	m_RetryLoadPending = false;
	m_RetryLoadDeadline = 0;
	m_RetryLoadNextAttempt = 0;
	m_PendingView = false;
	m_PendingMap = aMap;
	m_PendingRank = std::clamp(Rank, 1, 9999);
	m_PendingDemo.clear();
	m_PendingMode = EPendingMode::GHOST;
	// 显式请求不能被上一次后台清单失败冷却阻塞。
	if(!m_ManifestLoaded)
		m_ManifestFailed = false;
	m_StartPending = true;
	log_info("rank_ghost", "lookup queued: map='%s' rank=%d", aMap, m_PendingRank);
}

void CRankGhost::StartPendingLookup(const char *pDemoName, EPendingMode Mode)
{
	if(pDemoName == nullptr || pDemoName[0] == '\0')
		return;
	if(m_Stage != EStage::IDLE || m_StartPending)
	{
		Echo(Localize("Rank ghost: another task is already running"));
		return;
	}

	m_RetryLoadPending = false;
	m_RetryLoadDeadline = 0;
	m_RetryLoadNextAttempt = 0;
	m_PendingView = false;
	m_PendingMap.clear();
	m_PendingDemo = pDemoName;
	m_PendingMode = Mode;
	if(!m_ManifestLoaded)
		m_ManifestFailed = false;
	m_StartPending = true;
	log_info("rank_ghost", "request queued: demo='%s' mode=%s", pDemoName, Mode == EPendingMode::DEMO_ONLY ? "demo" : "ghost");
}

CRankGhost::EManifestState CRankGhost::ManifestState() const
{
	// 磁盘缓存或内存索引已就绪即可立即查询；后台校验不把列表打回加载中。
	if(m_ManifestLoaded)
		return EManifestState::READY;
	if(ManifestIOInProgress())
		return EManifestState::LOADING;
	if(m_ManifestFailed)
		return EManifestState::FAILED;
	return EManifestState::UNKNOWN;
}

void CRankGhost::EnsureManifest(bool Force)
{
	if(ManifestIOInProgress())
		return;
	const int64_t Now = time_get();
	if(m_ManifestLoaded)
	{
		// 磁盘缓存载入后 LoadedAt 为 0：立即在后台向服务端确认一次。
		if(!Force && m_ManifestLoadedAt != 0 && Now - m_ManifestLoadedAt < time_freq() * MANIFEST_CACHE_TTL_SECONDS)
			return;
		// 失败后冷却一段时间再自动重试，避免页面每帧都发起请求
		if(!Force && m_ManifestFailed && Now - m_ManifestFailedAt < time_freq() * 60)
			return;
		StartManifestRefresh(m_ManifestHasRemoteLastModified);
		return;
	}
	// 失败后冷却一段时间再自动重试，避免页面每帧都发起请求
	if(!Force && m_ManifestFailed && Now - m_ManifestFailedAt < time_freq() * 60)
		return;
	if(!m_ManifestCacheLoadAttempted)
	{
		m_ManifestCacheLoadAttempted = true;
		if(StartManifestCacheLoad())
			return;
	}
	StartManifestRefresh(false);
}

void CRankGhost::RefreshManifest()
{
	CancelRunSwitch();
	if(m_Stage != EStage::IDLE)
		AbortTask();
	CancelManifestIO();
	m_ManifestFailed = false;
	m_ManifestFailedAt = 0;
	// 强制刷新时也走 HEAD/GET 校验；已加载的缓存保留到新内容验证通过为止。
	StartManifestRefresh(m_ManifestLoaded && m_ManifestHasRemoteLastModified);
}

std::vector<qmclient::rank_demo::SEntry> CRankGhost::CollectRankEntries(const char *pMap, int Rank) const
{
	std::vector<SEntry> Out;
	if(m_ManifestLoaded)
		qmclient::rank_demo::CollectRankEntries(m_Manifest, pMap, Rank, Out);
	return Out;
}

std::vector<qmclient::rank_demo::SEntry> CRankGhost::CollectSearchEntries(const char *pQuery, int Rank) const
{
	std::vector<SEntry> Out;
	if(m_ManifestLoaded)
		qmclient::rank_demo::CollectSearchEntries(m_Manifest, pQuery, Rank, Out);
	return Out;
}

const qmclient::rank_demo::SListSnapshot &CRankGhost::ReplayList(const char *pMap, const char *pQuery, const qmclient::rank_demo::SSortState &Sort, const qmclient::rank_demo::SListSelection &Selection)
{
	static const qmclient::rank_demo::SListSnapshot Empty;
	if(!m_ManifestLoaded)
		return Empty;
	return m_ListCache.Get(m_Manifest, m_ManifestGeneration, pMap, pQuery, Sort, Selection);
}

void CRankGhost::EnsureFolders(IStorage *pStorage)
{
	if(pStorage == nullptr)
		return;
	qm_storage::EnsureFolder(pStorage, RANK1_ROOT);
	qm_storage::EnsureFolder(pStorage, DEMO_CACHE_DIR);
	char aGhostDir[IO_MAX_PATH_LENGTH];
	str_format(aGhostDir, sizeof(aGhostDir), "%s/%s", RANK1_ROOT, GHOST_SUBDIR);
	qm_storage::EnsureFolder(pStorage, aGhostDir);
	// 顺手清理已迁移完毕的遗留目录，demo 浏览器不再显示无效入口
	RemoveLegacyDemoDirIfEmpty(pStorage, LEGACY_DEMO_DIR);
}

void CRankGhost::RequestGhostForDemo(const char *pDemoName)
{
	StartPendingLookup(pDemoName, EPendingMode::GHOST);
}

void CRankGhost::RequestGhostViewForDemo(const char *pDemoName)
{
	if(pDemoName == nullptr || pDemoName[0] == '\0')
		return;
	// 仅当已加载的影子正是该 demo 对应的条目时才直接进入查看模式；
	// 加载的是别的条目时走加载管线（会先卸载旧影子再加载正确目标）
	for(const SEntry &Entry : m_vEntries)
	{
		if(Entry.m_Demo != pDemoName)
			continue;
		if(IsEntryGhostActive(Entry))
		{
			if(!m_ViewMode)
				EnterViewMode();
			return;
		}
		char aDemoPath[IO_MAX_PATH_LENGTH];
		if(!IsEntryDemoCached(Entry, aDemoPath, sizeof(aDemoPath)))
		{
			// 新行为：先只下载回放，下载完成后由玩家再点一次进入查看模式。
			// 下载走并行下载队列，不占用影子转换状态机；另一条下载进行中也能继续。
			RequestDemoDownload(pDemoName);
			return;
		}
		break;
	}
	if(m_Stage != EStage::IDLE || m_StartPending)
	{
		Echo(Localize("Rank ghost: another task is already running"));
		return;
	}
	StartPendingLookup(pDemoName, EPendingMode::GHOST);
	// 排队成功后登记查看意图；StartPendingLookup 会先清掉上一条请求残留的标记。
	if(m_StartPending)
		m_PendingView = true;
}

void CRankGhost::RequestGhostOff()
{
	m_UnloadPending = true;
}

void CRankGhost::RequestDemoDownload(const char *pDemoName)
{
	if(pDemoName == nullptr || pDemoName[0] == '\0')
		return;
	if(IsDemoDownloadQueued(pDemoName))
		return;
	SDemoDownloadTask Task;
	Task.m_Demo = pDemoName;
	try
	{
		m_vDemoDownloads.push_back(std::move(Task));
	}
	catch(const std::bad_alloc &)
	{
		ShowToast(EQmToastKind::FAILED, Localize("Failed to download the rank 1 demo"));
		return;
	}
	// 清单尚未就绪时先拉取；显式入队应跳过后台失败冷却。
	// UpdateDemoDownloads 会在清单到达后统一启动所有请求。
	if(!m_ManifestLoaded)
	{
		m_ManifestFailed = false;
		EnsureManifest();
	}
	UpdateDemoDownloads();
}

bool CRankGhost::IsDemoDownloadQueued(const char *pDemoName) const
{
	if(pDemoName == nullptr || pDemoName[0] == '\0')
		return false;
	return std::any_of(m_vDemoDownloads.begin(), m_vDemoDownloads.end(), [&](const SDemoDownloadTask &Task) {
		return Task.m_Demo == pDemoName;
	});
}

bool CRankGhost::IsBusy() const
{
	return m_Stage != EStage::IDLE || m_StartPending;
}

CRankGhost::STaskProgress CRankGhost::TaskProgress() const
{
	STaskProgress Progress;
	Progress.m_Stage = m_Stage;
	switch(m_Stage)
	{
	case EStage::FETCH_DEMO:
	case EStage::FETCH_DEMO_ONLY:
		if(m_pPrepareJob)
			Progress.m_Percent = 100;
		else if(m_pDemoRequest)
			Progress.m_Percent = std::clamp(m_pDemoRequest->Progress(), 0, 100);
		break;
	case EStage::PARSE:
		if(m_pParse)
			Progress.m_Percent = m_pParse->m_Percent.load(std::memory_order_relaxed);
		break;
	case EStage::PARSE_LOADING:
	case EStage::PARSE_WRITING:
	case EStage::GHOST_LOADING:
		break;
	case EStage::DEMO_VALIDATING:
		Progress.m_Percent = 100;
		break;
	default:
		break;
	}
	return Progress;
}

bool CRankGhost::EntryTaskProgress(const SEntry &Entry, EEntryTaskPhase &Phase, int &Percent) const
{
	Phase = EEntryTaskPhase::NONE;
	Percent = 0;
	// 按 demo 名请求时以 m_PendingDemo 为准；按地图/名次请求时
	// 清单解析完成后以 m_ActiveEntry 为准。
	const bool Matches = !m_PendingDemo.empty() ? Entry.m_Demo == m_PendingDemo : Entry.m_Demo == m_ActiveEntry.m_Demo;
	if(Matches)
	{
		// 请求已登记但主循环还没开始下载（m_StartPending / m_PendingView）不是下载进度，
		// 不能先报一个 0%；等真正进入 FETCH_DEMO 再显示。
		const STaskProgress Progress = TaskProgress();
		switch(Progress.m_Stage)
		{
		case EStage::FETCH_DEMO:
		case EStage::FETCH_DEMO_ONLY:
			Phase = EEntryTaskPhase::DOWNLOAD;
			Percent = Progress.m_Percent;
			return true;
		case EStage::PARSE:
		case EStage::PARSE_LOADING:
		case EStage::PARSE_WRITING:
			Phase = EEntryTaskPhase::CONVERT;
			Percent = Progress.m_Percent;
			return true;
		case EStage::GHOST_LOADING:
			Phase = EEntryTaskPhase::CONVERT;
			Percent = 100;
			return true;
		case EStage::DEMO_VALIDATING:
			Phase = EEntryTaskPhase::DOWNLOAD;
			Percent = 100;
			return true;
		default:
			break;
		}
	}
	// 并行下载任务独立于主状态机，逐条按 demo 名匹配。
	for(const SDemoDownloadTask &Task : m_vDemoDownloads)
	{
		if(Task.m_Demo != Entry.m_Demo)
			continue;
		if(Task.m_Phase == SDemoDownloadTask::EPhase::DOWNLOADING)
		{
			Phase = EEntryTaskPhase::DOWNLOAD;
			Percent = Task.m_pRequest ? std::clamp(Task.m_pRequest->Progress(), 0, 100) : 0;
			return true;
		}
		if(Task.m_Phase == SDemoDownloadTask::EPhase::VALIDATING)
		{
			Phase = EEntryTaskPhase::DOWNLOAD;
			Percent = 100;
			return true;
		}
		return false;
	}
	return false;
}

bool CRankGhost::DescribeTask(char *pBuf, size_t BufSize) const
{
	pBuf[0] = '\0';
	const STaskProgress Progress = TaskProgress();
	switch(Progress.m_Stage)
	{
	case EStage::FETCH_DEMO:
	case EStage::FETCH_DEMO_ONLY:
		if(!m_pDemoRequest && !m_pPrepareJob)
			return false;
		if(Progress.m_Percent > 0)
			str_format(pBuf, BufSize, Localize("Rank ghost: downloading the replay (%d%%)"), Progress.m_Percent);
		else
			str_copy(pBuf, Localize("Rank ghost: downloading the replay ..."), BufSize);
		return true;
	case EStage::PARSE:
		if(!m_pParse)
			return false;
		if(m_pImport)
			str_format(pBuf, BufSize, "%s (%d%%)", Localize("Loading Demo"), Progress.m_Percent);
		else
			str_format(pBuf, BufSize, Localize("Rank ghost: converting the replay (%d%%)"), Progress.m_Percent);
		return true;
	case EStage::PARSE_LOADING:
	case EStage::PARSE_WRITING:
		if(m_pImport)
			str_copy(pBuf, Localize("Loading Demo"), BufSize);
		else
			str_copy(pBuf, Localize("Rank ghost: converting the replay ..."), BufSize);
		return true;
	case EStage::GHOST_LOADING:
		str_copy(pBuf, Localize("Rank ghost: converting the replay ..."), BufSize);
		return true;
	case EStage::DEMO_VALIDATING:
		str_copy(pBuf, Localize("Rank ghost: downloading the replay ..."), BufSize);
		return true;
	default:
		break;
	}
	for(const SDemoDownloadTask &Task : m_vDemoDownloads)
	{
		if(Task.m_Phase == SDemoDownloadTask::EPhase::DOWNLOADING && Task.m_pRequest)
		{
			const int Percent = std::clamp(Task.m_pRequest->Progress(), 0, 100);
			if(Percent > 0)
				str_format(pBuf, BufSize, Localize("Rank ghost: downloading the replay (%d%%)"), Percent);
			else
				str_copy(pBuf, Localize("Rank ghost: downloading the replay ..."), BufSize);
			return true;
		}
		if(Task.m_Phase == SDemoDownloadTask::EPhase::VALIDATING)
		{
			str_copy(pBuf, Localize("Rank ghost: downloading the replay ..."), BufSize);
			return true;
		}
	}
	return false;
}

void CRankGhost::BuildEntryCachePaths(const SEntry &Entry, char *pDemoPath, size_t DemoPathSize, char *pGhostPath, size_t GhostPathSize)
{
	char aSafeMap[64];
	str_copy(aSafeMap, Entry.m_Map.c_str(), sizeof(aSafeMap));
	str_sanitize_filename(aSafeMap);

	char aSafeTime[32];
	str_copy(aSafeTime, Entry.m_Time.c_str(), sizeof(aSafeTime));
	str_sanitize_filename(aSafeTime);

	// 完整 demo 名是回放内容身份：同一 demo 的多名成员共享一份缓存，
	// 不同 demo 即使地图、名次、模式与成绩完全相同也不会串场。
	char aSafeDemo[256];
	EntryCacheIdentity(Entry, aSafeDemo, sizeof(aSafeDemo));

	str_format(pDemoPath, DemoPathSize, "%s/%s_rank%d_%s_%ss_%s.demo",
		DEMO_CACHE_DIR, aSafeMap, Entry.m_Rank,
		IsTeamEntry(Entry) ? "team" : "solo", aSafeTime, aSafeDemo);
	// 影子缓存版本只影响派生轨迹，不影响 demo 缓存身份。v4 增加二段跳判定位与
	// 深度冻结独立标记；旧缓存会被重新分轨，已下载的 demo 直接复用。
	const int GhostVersion = 4;
	str_format(pGhostPath, GhostPathSize, "%s/%s/%s_rank%d_%s_%ss_%s_v%d.gho",
		RANK1_ROOT, GHOST_SUBDIR, aSafeMap, Entry.m_Rank,
		IsTeamEntry(Entry) ? "team" : "solo", aSafeTime, aSafeDemo, GhostVersion);
}

bool CRankGhost::IsEntryDemoCached(const SEntry &Entry, char *pDemoPath, size_t DemoPathSize) const
{
	char aGhostPath[IO_MAX_PATH_LENGTH];
	BuildEntryCachePaths(Entry, pDemoPath, DemoPathSize, aGhostPath, sizeof(aGhostPath));
	return Storage()->FileExists(pDemoPath, IStorage::TYPE_SAVE);
}

bool CRankGhost::IsEntryGhostCached(const SEntry &Entry, char *pGhostPath, size_t GhostPathSize) const
{
	char aDemoPath[IO_MAX_PATH_LENGTH];
	BuildEntryCachePaths(Entry, aDemoPath, sizeof(aDemoPath), pGhostPath, GhostPathSize);
	return GhostCacheExists(Storage(), pGhostPath);
}

qmclient::rank_demo::SReplayFiles CRankGhost::ReplayFiles(int Index)
{
	return m_ListCache.Files(Index, time_get(), time_freq() / 2, [this](const SEntry &Entry) {
		char aDemoPath[IO_MAX_PATH_LENGTH];
		char aGhostPath[IO_MAX_PATH_LENGTH];
		BuildEntryCachePaths(Entry, aDemoPath, sizeof(aDemoPath), aGhostPath, sizeof(aGhostPath));
		return qmclient::rank_demo::SReplayFiles{Storage()->FileExists(aDemoPath, IStorage::TYPE_SAVE), GhostCacheExists(Storage(), aGhostPath)};
	});
}

bool CRankGhost::IsEntryGhostActive(const SEntry &Entry) const
{
	return LoadedGhostCountForEntry(Entry) > 0;
}

int CRankGhost::LoadedGhostCountForEntry(const SEntry &Entry) const
{
	if(m_LoadedRun)
		return m_LoadedRun->m_Demo == Entry.m_Demo ? static_cast<int>(m_vLoadedGhostPaths.size()) : 0;
	if(m_vLoadedGhostPaths.empty())
		return 0;
	char aDemoPath[IO_MAX_PATH_LENGTH];
	char aGhostPath[IO_MAX_PATH_LENGTH];
	BuildEntryCachePaths(Entry, aDemoPath, sizeof(aDemoPath), aGhostPath, sizeof(aGhostPath));
	// 单文件精确匹配；多轨目录按前缀（<base>/）匹配任意已加载轨迹
	char aGroupPrefix[IO_MAX_PATH_LENGTH];
	str_copy(aGroupPrefix, aGhostPath, sizeof(aGroupPrefix));
	const size_t Len = str_length(aGroupPrefix);
	if(Len > 4 && str_endswith(aGroupPrefix, ".gho"))
		aGroupPrefix[Len - 4] = '\0';
	str_append(aGroupPrefix, "/", sizeof(aGroupPrefix));
	int Count = 0;
	for(const std::string &Path : m_vLoadedGhostPaths)
	{
		if(str_comp(Path.c_str(), aGhostPath) == 0 || str_startswith(Path.c_str(), aGroupPrefix))
			Count++;
	}
	return Count;
}

void CRankGhost::DeleteEntryCache(const SEntry &Entry)
{
	char aDemoPath[IO_MAX_PATH_LENGTH];
	char aGhostPath[IO_MAX_PATH_LENGTH];
	BuildEntryCachePaths(Entry, aDemoPath, sizeof(aDemoPath), aGhostPath, sizeof(aGhostPath));
	const bool IsActiveEntry = Entry.m_Demo == m_ActiveEntry.m_Demo;
	if(IsEntryGhostActive(Entry))
	{
		UnloadGhost();
	}
	if(IsActiveEntry)
	{
		// 删除同时取消等待地图、加载和“加载后进入查看模式”的后续动作，
		// 否则进入目标地图后会自动重新下载，删除按钮等于无效。
		m_PendingView = false;
		m_RetryLoadPending = false;
		m_RetryLoadDeadline = 0;
		m_RetryLoadNextAttempt = 0;
		m_PendingNotify.clear();
	}
	Storage()->RemoveFile(aDemoPath, IStorage::TYPE_SAVE);
	RemoveGhostCacheFiles(Storage(), aGhostPath);
	m_ListCache.InvalidateFiles();
}

void CRankGhost::LookupInManifest()
{
	m_PreparedMetadata.reset();
	// 目录准备与旧影子清理：无论当前地图是否有官方回放都执行，
	// 保证“回放目录”按钮与迁移逻辑不依赖具体条目
	EnsureFolders(Storage());
	qmclient::rank_ghost::CleanupLegacyGhosts(*Storage(), LEGACY_GHOST_DIR);

	// 仅预热清单的浏览请求（地图回放页 EnsureManifest）没有待执行目标
	if(m_PendingMap.empty() && m_PendingDemo.empty())
		return;

	// 精确匹配：地图回放页按 manifest 的 demo 名发起（同一 demo 可能有
	// 多条成员记录，任取其一即可，缓存路径与内容都相同）
	const SEntry *pEntry = nullptr;
	if(!m_PendingDemo.empty())
	{
		for(const SEntry &Entry : m_vEntries)
		{
			if(Entry.m_Demo == m_PendingDemo)
			{
				pEntry = &Entry;
				break;
			}
		}
		if(pEntry == nullptr)
		{
			char aBuf[256];
			str_format(aBuf, sizeof(aBuf), Localize("Rank ghost: no official replay found for '%s'"), m_PendingDemo.c_str());
			Fail(aBuf);
			return;
		}
	}
	else
	{
		// 同一名次可能有历史记录，取最新完成的一条
		pEntry = qmclient::rank_demo::FindLatest(m_vEntries, m_PendingMap.c_str(), m_PendingRank);
	}
	if(pEntry == nullptr)
	{
		char aBuf[256];
		str_format(aBuf, sizeof(aBuf), Localize("Rank ghost: no official replay for '%s' rank %d"),
			m_PendingMap.c_str(), m_PendingRank);
		Fail(aBuf);
		return;
	}

	m_ActiveEntry = *pEntry;
	log_info("rank_ghost", "entry found: demo='%s' time='%s' cid=%d", m_ActiveEntry.m_Demo.c_str(), m_ActiveEntry.m_Time.c_str(), m_ActiveEntry.m_Cid);
	// 仅下载回放不需要可播放影子；只有影子/查看请求才在这里拒绝。
	if(m_PendingMode != EPendingMode::DEMO_ONLY && m_ActiveEntry.m_HasGhosts && m_ActiveEntry.m_vGhosts.empty())
	{
		Fail(Localize("Rank ghost: this replay has no playable tee"));
		return;
	}

	// manifest 缺 ts 字段时用 0 兜底，避免生成异常的文件名
	const int64_t DemoModifiedAt = m_ActiveEntry.m_Ts == std::numeric_limits<int64_t>::min() ? 0 : m_ActiveEntry.m_Ts;

	// 可读缓存命名：<map>_rank<N>_<kind>_<time>s_<完整demo名>
	BuildEntryCachePaths(m_ActiveEntry, m_aDemoStoragePath, sizeof(m_aDemoStoragePath), m_aGhostStoragePath, sizeof(m_aGhostStoragePath));

	// 旧 demo 内容有效：搬运到新目录复用（目录已由 EnsureFolders 创建）
	{
		const char *pBaseName = strrchr(m_aDemoStoragePath, '/');
		pBaseName = pBaseName != nullptr ? pBaseName + 1 : m_aDemoStoragePath;
		char aOldNamedDemo[IO_MAX_PATH_LENGTH];
		str_format(aOldNamedDemo, sizeof(aOldNamedDemo), "%s/%s", LEGACY_DEMO_DIR, pBaseName);
		char aSafeDemo[256];
		MakeSafeCacheName(m_ActiveEntry.m_Demo.c_str(), aSafeDemo, sizeof(aSafeDemo));
		char aLegacyNamedDemo[IO_MAX_PATH_LENGTH];
		str_format(aLegacyNamedDemo, sizeof(aLegacyNamedDemo), "%s/%s_%lld.demo", LEGACY_DEMO_DIR, aSafeDemo, (long long)DemoModifiedAt);
		MigrateLegacyDemos(Storage(), m_aDemoStoragePath, aOldNamedDemo, aLegacyNamedDemo);
	}
	// 仅下载回放：不复用已有影子，也不进入解析。
	if(m_PendingMode == EPendingMode::DEMO_ONLY)
	{
		EnsureDemoOnlyReady();
		return;
	}

	char aRankGhostDir[IO_MAX_PATH_LENGTH];
	str_format(aRankGhostDir, sizeof(aRankGhostDir), "%s/%s", RANK1_ROOT, GHOST_SUBDIR);
	// 清理旧命名缓存与完全重名的重复文件；实际命中路径已由完整 demo 名决定。
	PruneRankGhostCaches(Storage(), aRankGhostDir, DEMO_CACHE_DIR);

	// 已生成过 ghost：直接加载（多轨目录优先于单文件）
	{
		char aDemoPathProbe[IO_MAX_PATH_LENGTH];
		char aGhostPathProbe[IO_MAX_PATH_LENGTH];
		BuildEntryCachePaths(m_ActiveEntry, aDemoPathProbe, sizeof(aDemoPathProbe), aGhostPathProbe, sizeof(aGhostPathProbe));
		char aGroupDir[IO_MAX_PATH_LENGTH];
		str_copy(aGroupDir, aGhostPathProbe, sizeof(aGroupDir));
		const size_t Len = str_length(aGroupDir);
		if(Len > 4 && str_endswith(aGroupDir, ".gho"))
			aGroupDir[Len - 4] = '\0';
		const bool HasGroup = Storage()->FolderExists(aGroupDir, IStorage::TYPE_SAVE) && !ListCacheFiles(Storage(), aGroupDir, ".gho").empty();
		const bool HasFile = Storage()->FileExists(aGhostPathProbe, IStorage::TYPE_SAVE);
		if(HasGroup || HasFile)
		{
			if(Storage()->FileExists(m_aDemoStoragePath, IStorage::TYPE_SAVE))
				StartParse(true);
			else
				LoadCachedGhost();
			return;
		}
	}

	// 已下载过回放：直接解析
	if(Storage()->FileExists(m_aDemoStoragePath, IStorage::TYPE_SAVE))
	{
		StartParse();
		return;
	}

	StartDemoFetch();
}

void CRankGhost::OnGhostsUnloaded()
{
	CancelRunSwitch();
	m_LoadedRun.reset();
	m_LoadedMetadata.reset();
	// 引擎侧已清空全部槽位，这里只同步本地记录
	m_pLoadedImport.reset();
	m_RecordedWorld = {};
	m_aLoadedReplayFilename[0] = '\0';
	m_vLoadedSlots.clear();
	m_vLoadedGhostPaths.clear();
	m_vLoadedGhostTeams.clear();
	m_GhostTeamsByFile.clear();
	m_aLoadingGroupPrefix[0] = '\0';
	// 槽位没了，查看模式的独立时钟/查看会话/开关画布也必须一起结束。
	EndViewSessionState();
	m_LastAlignedRaceTick = -1;
}

void CRankGhost::OnGhostLoaded(const char *pStoragePath, int Slot)
{
	char aRankGhostPrefix[IO_MAX_PATH_LENGTH];
	str_format(aRankGhostPrefix, sizeof(aRankGhostPrefix), "%s/%s/", RANK1_ROOT, GHOST_SUBDIR);
	if(Slot < 0 || pStoragePath == nullptr || !str_startswith(pStoragePath, aRankGhostPrefix))
		return;
	// 只登记本次任务加载的影子：单文件必须精确匹配，组内任意轨迹按前缀匹配
	const bool IsGroupMember = m_aLoadingGroupPrefix[0] != '\0' && str_startswith(pStoragePath, m_aLoadingGroupPrefix);
	const bool IsSingleTarget = str_comp(pStoragePath, m_aGhostStoragePath) == 0;
	if(!IsGroupMember && !IsSingleTarget)
		return;
	if(std::find(m_vLoadedSlots.begin(), m_vLoadedSlots.end(), Slot) != m_vLoadedSlots.end())
		return;
	RegisterLoadedGhost(pStoragePath, Slot);
	RefreshGhostList();
}

void CRankGhost::OnGhostUnloaded(int Slot)
{
	for(size_t i = 0; i < m_vLoadedSlots.size(); i++)
	{
		if(m_vLoadedSlots[i] != Slot)
			continue;
		if((int)i < m_ViewSelected)
			--m_ViewSelected;
		m_ViewMembers.Remove(i);
		m_vLoadedSlots.erase(m_vLoadedSlots.begin() + i);
		m_vLoadedGhostPaths.erase(m_vLoadedGhostPaths.begin() + i);
		if((int)i < (int)m_vLoadedGhostTeams.size())
			m_vLoadedGhostTeams.erase(m_vLoadedGhostTeams.begin() + i);
		break;
	}
	if(m_vLoadedSlots.empty())
		EndViewSessionState();
	else if(m_ViewSelected >= (int)m_vLoadedSlots.size())
		m_ViewSelected = 0;
	m_LastAlignedRaceTick = -1;
}

// 按条目加载缓存：多轨目录（<base>/）优先，其次单文件（<base>.gho）
bool CRankGhost::LoadGhostTarget(bool *pHaveTimeline, SParseState *pPrepared)
{
	char aGroupDir[IO_MAX_PATH_LENGTH];
	str_copy(aGroupDir, m_aGhostStoragePath, sizeof(aGroupDir));
	const size_t Len = str_length(aGroupDir);
	if(Len > 4 && str_endswith(aGroupDir, ".gho"))
		aGroupDir[Len - 4] = '\0';

	if(Storage()->FolderExists(aGroupDir, IStorage::TYPE_SAVE) && !ListCacheFiles(Storage(), aGroupDir, ".gho").empty())
	{
		if(!LoadGhostGroup(aGroupDir, pPrepared))
			return false;
	}
	else if(Storage()->FileExists(m_aGhostStoragePath, IStorage::TYPE_SAVE))
	{
		if(!LoadGhostFile(m_aGhostStoragePath, pPrepared))
			return false;
	}
	else
		return false;

	// 查看模式时间线（事件/开关状态）与影子一起加载
	if(pPrepared)
	{
		AdoptTimeline(*pPrepared);
		return true;
	}
	const bool HaveTimeline = LoadViewTimeline();
	if(pHaveTimeline)
		*pHaveTimeline = HaveTimeline;
	return true;
}

int CRankGhost::LoadTrack(const char *pPath, SParseState *pPrepared)
{
	auto &Ghost = GameClient()->m_Ghost;
	if(!pPrepared)
		return Ghost.Load(pPath);
	for(auto *pTrack : pPrepared->m_vpTracks)
	{
		if(pTrack->m_Filename == pPath)
			return Ghost.LoadPrepared(pPath, pTrack->m_aOwner, pTrack->m_Skin, pPrepared->m_Context.m_RunStart, std::move(pTrack->m_Path));
	}
	return -1;
}

bool CRankGhost::LoadGhostFile(const char *pStoragePath, SParseState *pPrepared)
{
	// 切换前先读出新轨迹，缓存损坏时当前播放仍然可用。
	if(!m_RunSwitch)
		UnloadGhost();
	const int Slot = LoadTrack(pStoragePath, pPrepared);
	if(Slot < 0)
		return false;
	if(m_RunSwitch)
		UnloadGhost();
	m_aLoadingGroupPrefix[0] = '\0';
	m_GhostTeamsByFile.clear();
	{
		std::vector<SGhostTeamEntry> vEntries;
		const std::string MetadataPath = QmGhostTeamMetadataForSingleFile(pStoragePath);
		if(QmReadGhostTeamMetadata(Storage(), MetadataPath.c_str(), vEntries))
			for(const SGhostTeamEntry &Entry : vEntries)
				m_GhostTeamsByFile[Entry.m_Filename] = Entry.m_Team;
	}
	RegisterLoadedGhost(pStoragePath, Slot);
	AfterGhostLoaded();
	return true;
}

bool CRankGhost::LoadGhostGroup(const char *pDir, SParseState *pPrepared)
{
	std::vector<SCacheNameTime> vFiles = ListCacheFiles(Storage(), pDir, ".gho");
	std::sort(vFiles.begin(), vFiles.end(), [](const SCacheNameTime &A, const SCacheNameTime &B) {
		return str_comp(A.m_Name.c_str(), B.m_Name.c_str()) < 0;
	});

	std::vector<std::string> vValidFiles;
	int Failed = 0;
	for(const SCacheNameTime &File : vFiles)
	{
		char aPath[IO_MAX_PATH_LENGTH];
		str_format(aPath, sizeof(aPath), "%s/%s", pDir, File.m_Name.c_str());
		if(pPrepared || GameClient()->m_Ghost.CanLoad(aPath))
			vValidFiles.emplace_back(aPath);
		else
			Failed++;
	}
	if(vValidFiles.empty())
	{
		if(Failed > 0)
		{
			char aBuf[128];
			str_format(aBuf, sizeof(aBuf), Localize("Rank ghost: %d tees could not be loaded"), Failed);
			Echo(aBuf);
		}
		return false;
	}

	if(!m_RunSwitch)
		UnloadGhost();
	const int FreeSlots = GameClient()->m_Ghost.FreeSlots();
	const bool Truncated = (int)vValidFiles.size() > FreeSlots;
	std::vector<std::pair<size_t, int>> vLoaded;
	vLoaded.reserve(std::min(vValidFiles.size(), static_cast<size_t>(FreeSlots)));
	for(size_t i = 0; i < vValidFiles.size() && (int)vLoaded.size() < FreeSlots; ++i)
	{
		const int Slot = LoadTrack(vValidFiles[i].c_str(), pPrepared);
		if(Slot >= 0)
			vLoaded.emplace_back(i, Slot);
		else
			++Failed;
	}
	if(vLoaded.empty())
		return false;
	if(m_RunSwitch)
		UnloadGhost();
	str_format(m_aLoadingGroupPrefix, sizeof(m_aLoadingGroupPrefix), "%s/", pDir);
	m_GhostTeamsByFile.clear();
	{
		char aMetadataPath[IO_MAX_PATH_LENGTH];
		str_format(aMetadataPath, sizeof(aMetadataPath), "%s/%s", pDir, QmGhostTeamMetadataName());
		std::vector<SGhostTeamEntry> vEntries;
		if(QmReadGhostTeamMetadata(Storage(), aMetadataPath, vEntries))
			for(const SGhostTeamEntry &Entry : vEntries)
				m_GhostTeamsByFile[Entry.m_Filename] = Entry.m_Team;
	}

	for(const auto &[Index, Slot] : vLoaded)
		RegisterLoadedGhost(vValidFiles[Index].c_str(), Slot);
	const int Loaded = static_cast<int>(vLoaded.size());
	if(Truncated)
		Echo(Localize("Rank ghost: some tees were not loaded (not enough ghost slots)"));
	if(Failed > 0)
	{
		char aBuf[128];
		str_format(aBuf, sizeof(aBuf), Localize("Rank ghost: %d tees could not be loaded"), Failed);
		Echo(aBuf);
	}
	log_info("rank_ghost", "ghost group loaded: %d tracks from '%s'", Loaded, pDir);
	AfterGhostLoaded();
	return true;
}

bool CRankGhost::LoadGhostFile(const char *pStoragePath)
{
	UnloadGhost();
	m_aLoadingGroupPrefix[0] = '\0';
	m_GhostTeamsByFile.clear();
	{
		std::vector<SGhostTeamEntry> vEntries;
		const std::string MetadataPath = QmGhostTeamMetadataForSingleFile(pStoragePath);
		if(QmReadGhostTeamMetadata(Storage(), MetadataPath.c_str(), vEntries))
			for(const SGhostTeamEntry &Entry : vEntries)
				m_GhostTeamsByFile[Entry.m_Filename] = Entry.m_Team;
	}
	const int Slot = GameClient()->m_Ghost.Load(pStoragePath);
	if(Slot < 0)
		return false;
	RegisterLoadedGhost(pStoragePath, Slot);
	AfterGhostLoaded();
	return true;
}

bool CRankGhost::LoadGhostGroup(const char *pDir)
{
	std::vector<SCacheNameTime> vFiles = ListCacheFiles(Storage(), pDir, ".gho");
	std::sort(vFiles.begin(), vFiles.end(), [](const SCacheNameTime &A, const SCacheNameTime &B) {
		return str_comp(A.m_Name.c_str(), B.m_Name.c_str()) < 0;
	});

	std::vector<std::string> vValidFiles;
	int Failed = 0;
	for(const SCacheNameTime &File : vFiles)
	{
		char aPath[IO_MAX_PATH_LENGTH];
		str_format(aPath, sizeof(aPath), "%s/%s", pDir, File.m_Name.c_str());
		if(GameClient()->m_Ghost.CanLoad(aPath))
			vValidFiles.emplace_back(aPath);
		else
			Failed++;
	}
	if(vValidFiles.empty())
	{
		if(Failed > 0)
		{
			char aBuf[128];
			str_format(aBuf, sizeof(aBuf), Localize("Rank ghost: %d tees could not be loaded"), Failed);
			Echo(aBuf);
		}
		return false;
	}

	UnloadGhost();
	const int FreeSlots = GameClient()->m_Ghost.FreeSlots();
	const bool Truncated = (int)vValidFiles.size() > FreeSlots;
	std::vector<std::pair<size_t, int>> vLoaded;
	vLoaded.reserve(std::min(vValidFiles.size(), static_cast<size_t>(FreeSlots)));
	for(size_t i = 0; i < vValidFiles.size() && (int)vLoaded.size() < FreeSlots; ++i)
	{
		const int Slot = GameClient()->m_Ghost.Load(vValidFiles[i].c_str());
		if(Slot >= 0)
			vLoaded.emplace_back(i, Slot);
		else
			++Failed;
	}
	if(vLoaded.empty())
		return false;
	str_format(m_aLoadingGroupPrefix, sizeof(m_aLoadingGroupPrefix), "%s/", pDir);
	m_GhostTeamsByFile.clear();
	{
		char aMetadataPath[IO_MAX_PATH_LENGTH];
		str_format(aMetadataPath, sizeof(aMetadataPath), "%s/%s", pDir, QmGhostTeamMetadataName());
		std::vector<SGhostTeamEntry> vEntries;
		if(QmReadGhostTeamMetadata(Storage(), aMetadataPath, vEntries))
			for(const SGhostTeamEntry &Entry : vEntries)
				m_GhostTeamsByFile[Entry.m_Filename] = Entry.m_Team;
	}

	for(const auto &[Index, Slot] : vLoaded)
		RegisterLoadedGhost(vValidFiles[Index].c_str(), Slot);
	const int Loaded = static_cast<int>(vLoaded.size());
	if(Truncated)
		Echo(Localize("Rank ghost: some tees were not loaded (not enough ghost slots)"));
	if(Failed > 0)
	{
		char aBuf[128];
		str_format(aBuf, sizeof(aBuf), Localize("Rank ghost: %d tees could not be loaded"), Failed);
		Echo(aBuf);
	}
	log_info("rank_ghost", "ghost group loaded: %d tracks from '%s'", Loaded, pDir);
	AfterGhostLoaded();
	return true;
}

void CRankGhost::RegisterLoadedGhost(const char *pStoragePath, int Slot)
{
	m_vLoadedSlots.push_back(Slot);
	m_vLoadedGhostPaths.push_back(pStoragePath);
	const auto TeamIt = m_GhostTeamsByFile.find(QmGhostBasename(pStoragePath));
	m_vLoadedGhostTeams.push_back(TeamIt != m_GhostTeamsByFile.end() ? TeamIt->second : -1);
	// 新加载的影子需要在之后的帧里按玩家当前进度重新对齐
	m_LastAlignedRaceTick = -1;
}

// 加载成功后的公共收尾：按需进入查看模式
void CRankGhost::AfterGhostLoaded()
{
	m_ListCache.InvalidateFiles();
	RefreshGhostList();
	m_pLoadedImport = std::move(m_pImport);
	m_LoadedMetadata = std::exchange(m_PreparedMetadata, std::nullopt);
	if(!m_pLoadedImport && m_aDemoStoragePath[0] && !m_ActiveEntry.m_Demo.empty())
		m_LoadedRun = m_ActiveEntry;
	UpdateRunNeighbors();
	str_copy(m_aLoadedReplayFilename, m_aDemoStoragePath);
	if(m_PendingView)
	{
		m_PendingView = false;
		EnterViewMode();
		m_RunSwitch.reset();
	}
}

IDemoPlayer::CInfo CRankGhost::PlaybackInfo() const
{
	IDemoPlayer::CInfo Info = m_ViewPlaybackMetadata;
	const CGhost &Ghost = GameClient()->m_Ghost;
	Info.m_Paused = !Ghost.ManualPlaying();
	Info.m_Speed = Ghost.ManualSpeed();
	const auto &Range = Ghost.ManualTimeline();
	Info.m_FirstTick = Range.First();
	Info.m_LastTick = Range.Last();
	Info.m_CurrentTick = Range.ToAbsolute(Ghost.ManualPlaybackTick());
	return Info;
}

int CRankGhost::PlaybackTickSpeed() const { return Client()->GameTickSpeed(); }
IDemoPlayer *CRankGhost::PlaybackMetadataReader() const
{
	// 练习 /pg 组没有源 demo，不能把在线 demo player 的元数据借来回放；
	// 查看模式自己的 m_ViewPlaybackMetadata 已足够驱动进度条与播放头。
	return m_aLoadedReplayFilename[0] == '\0' ? nullptr : DemoPlayer();
}
void CRankGhost::PlaybackSeek(int Tick)
{
	if(IsViewModeActive())
		GameClient()->m_Ghost.ManualSeek(GameClient()->m_Ghost.ManualTimeline().ToRelative(Tick));
}
int CRankGhost::PlaybackAdjacentTick(int Tick, IDemoPlayer::ETickOffset Offset) const
{
	const CGhost &Ghost = GameClient()->m_Ghost;
	const auto &Range = Ghost.ManualTimeline();
	return Range.ToAbsolute(Ghost.ManualAdjacentTick(Range.ToRelative(Tick), Offset));
}

void CRankGhost::PlaybackSetPlaying(bool Playing)
{
	if(IsViewModeActive())
		GameClient()->m_Ghost.ManualSetPlaying(Playing);
}
void CRankGhost::PlaybackSetSpeed(float Speed)
{
	if(IsViewModeActive())
		GameClient()->m_Ghost.ManualSetSpeed(Speed);
}

std::shared_ptr<const void> CRankGhost::ViewDemoSourceOwner() const
{
	return m_pLoadedImport;
}

const CTeeRenderInfo *CRankGhost::ViewMemberRenderInfo(int Index) const
{
	if(Index < 0 || Index >= (int)m_vLoadedSlots.size())
		return nullptr;
	return GameClient()->m_Ghost.GetGhostRenderInfo(m_vLoadedSlots[Index]);
}

bool CRankGhost::ViewMemberPosition(int Index, vec2 *pPosition) const
{
	return IsViewModeActive() && Index >= 0 && Index < (int)m_vLoadedSlots.size() && GameClient()->m_Ghost.GetManualRenderPos(m_vLoadedSlots[Index], pPosition);
}

void CRankGhost::UnloadGhost()
{
	m_LoadedRun.reset();
	m_LoadedMetadata.reset();
	m_LastAlignedRaceTick = -1;
	EndViewSessionState();
	// 注意：这里不能清 m_PendingView —— 加载管线（LoadGhostFile/LoadGhostGroup）
	// 第一步就会调用本函数卸载旧影子，而 m_PendingView 正是"加载完成后进入查看
	// 模式"的请求标记；显式卸载/失败路径各自负责清除它。
	for(int Slot : m_vLoadedSlots)
		UnloadGhostSlot(Slot);
	m_pLoadedImport.reset();
	m_RecordedWorld = {};
	m_aLoadedReplayFilename[0] = '\0';
	m_vLoadedSlots.clear();
	m_vLoadedGhostPaths.clear();
	m_vLoadedGhostTeams.clear();
	m_GhostTeamsByFile.clear();
	m_aLoadingGroupPrefix[0] = '\0';
	// 查看时间线只对应当前影子，卸载即失效
	m_vViewEvents.clear();
	m_vViewSwitchStates.clear();
	m_vViewMessages.clear();
	m_ViewEventCursor = 0;
	m_ViewMessageCursor = 0;
	m_ViewAppliedSwitch = -1;
	m_ViewLastTick = -1;
	// 视角倍率随影子一起失效：新影子按自己的包围盒重新取景
	m_ViewZoomPersonal = 0.0f;
}

// 刷新 Ghost 页列表，并把我们占用的槽位写回列表项，
// 否则玩家打开 Ghost 页会看到影子文件显示为“未激活”。
void CRankGhost::RefreshGhostList()
{
	if(m_pTestHooks && m_pTestHooks->m_pRefreshGhostList)
	{
		m_pTestHooks->m_pRefreshGhostList(m_pTestHooks->m_pUser);
		return;
	}
	GameClient()->m_Menus.GhostlistPopulate();
	for(CMenus::CGhostItem &Item : GameClient()->m_Menus.m_vGhosts)
	{
		for(size_t i = 0; i < m_vLoadedGhostPaths.size(); i++)
		{
			if(str_comp(Item.m_aFilename, m_vLoadedGhostPaths[i].c_str()) == 0)
			{
				Item.m_Slot = m_vLoadedSlots[i];
				break;
			}
		}
	}
}

// CGhost 只在玩家从起点线前跨到线后的瞬间开始播放影子。
// 如果影子加载时玩家已经在跑图（或开始新一轮），这里主动把影子的播放起点
// 对齐到当前 run 的开始 tick，让影子立刻按当前进度出现在画面里。
void CRankGhost::AlignToCurrentRun()
{
	if(m_ViewMode)
	{
		// 查看模式使用独立时间线，不做跑图对齐
		m_LastAlignedRaceTick = -1;
		return;
	}
	if(m_vLoadedSlots.empty() || Client()->State() != IClient::STATE_ONLINE)
	{
		m_LastAlignedRaceTick = -1;
		return;
	}
	if(!GameClient()->m_GameInfo.m_Race || !GameClient()->m_Snap.m_pGameInfoObj || GameClient()->m_Snap.m_SpecInfo.m_Active)
	{
		m_LastAlignedRaceTick = -1;
		return;
	}

	const int RaceTick = LastRaceTick();
	if(RaceTick < 0)
	{
		// 还没出发：等玩家跨过起点线时由 CGhost 自行开始
		m_LastAlignedRaceTick = -1;
		return;
	}
	if(RaceTick == m_LastAlignedRaceTick)
		return;

	StartRenderGhost(RaceTick);
	m_LastAlignedRaceTick = RaceTick;
}

void CRankGhost::NotifyLoaded(const char *pOwner, const char *pTimeText)
{
	char aBuf[320];
	if(Client()->State() == IClient::STATE_ONLINE && LastRaceTick() >= 0)
	{
		// 玩家已在跑图中：影子会立即按当前进度对齐播放
		str_format(aBuf, sizeof(aBuf), Localize("Rank ghost loaded: %s, %s s. It follows your current run."),
			pOwner, pTimeText);
	}
	else
	{
		str_format(aBuf, sizeof(aBuf), Localize("Rank ghost loaded: %s, %s s. It plays when you cross the start line."),
			pOwner, pTimeText);
	}
	Echo(aBuf);
	ClearPendingRequest();
}

void CRankGhost::SParseState::RecordViewMessage(int RelTick, EViewMessageType Type, const int *pData, int NumInts)
{
	SViewMessage Message;
	Message.m_RelTick = RelTick;
	Message.m_Type = Type;
	mem_zero(Message.m_aData, sizeof(Message.m_aData));
	if(NumInts > 0)
		mem_copy(Message.m_aData, pData, (size_t)std::min(NumInts, (int)std::size(Message.m_aData)) * sizeof(int));
	if(m_vMessages.size() >= qmclient::rank_ghost::MAX_TIMELINE_BYTES / sizeof(Message))
	{
		m_Context.m_LimitExceeded = true;
		return;
	}
	m_vMessages.push_back(Message);
}

const CRankGhost::SViewMessage *CRankGhost::FindLatestViewMessage(EViewMessageType Type, int RelTick) const
{
	// 消息按 RelTick 非递减写入：从当前位置向前找第一条同类型且不晚于播放头的记录
	for(auto It = m_vViewMessages.rbegin(); It != m_vViewMessages.rend(); ++It)
	{
		if(It->m_Type != Type)
			continue;
		if(It->m_RelTick <= RelTick)
			return &*It;
	}
	return nullptr;
}

void CRankGhost::LoadCachedGhost()
{
	// 影子文件读取/解压放到后台任务，主线程只发布准备好的轨迹。
	StartGhostTargetLoad(EGhostLoadPurpose::LOOKUP);
}
