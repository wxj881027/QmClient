#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BACKGROUND_MAP_LOAD_JOB_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BACKGROUND_MAP_LOAD_JOB_H

#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <game/client/components/background.h>
#include <game/client/components/qmclient/map_image_requests.h>
#include <game/layers.h>

#include <memory>
#include <string>

// 地图文件在 worker 上读取与校验，完成后由主线程 Adopt；
// 实体背景与菜单主题共用，避免大文件在主线程做整文件哈希与解压准备。
class CBackgroundMapLoadJob final : public IJob
{
	std::unique_ptr<CBackgroundEngineMap> m_pMap;
	std::string m_MapPath;
	bool m_BackgroundOnly;
	SMapImageUsage m_ImageUsage;
	bool m_Success = false;

protected:
	void Run() override
	{
		if(State() == STATE_ABORTED)
			return;
		m_Success = m_pMap->Load(m_MapPath.c_str(), IStorage::TYPE_ALL);
		if(!m_Success || State() == STATE_ABORTED)
			return;
		CLayers Layers;
		Layers.Init(m_pMap.get(), true);
		m_Success = m_ImageUsage.Collect(Layers, m_BackgroundOnly, this);
	}

public:
	CBackgroundMapLoadJob(IStorage *pStorage, const char *pMapPath, bool BackgroundOnly = false) :
		m_pMap(std::make_unique<CBackgroundEngineMap>(pStorage)),
		m_MapPath(pMapPath),
		m_BackgroundOnly(BackgroundOnly)
	{
		Abortable(true);
	}

	const SMapImageUsage &ImageUsage() const { return m_ImageUsage; }
	const std::string &Path() const { return m_MapPath; }
	bool Succeeded() const { return m_Success; }
	CBackgroundEngineMap *Map() const { return m_pMap.get(); }
};

#endif
