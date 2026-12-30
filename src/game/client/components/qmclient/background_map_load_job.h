#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BACKGROUND_MAP_LOAD_JOB_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BACKGROUND_MAP_LOAD_JOB_H

#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <game/client/components/background.h>
#include <game/client/components/qmclient/map_image_requests.h>
#include <game/layers.h>

#include <string>
#include <utility>

// 地图文件在 worker 上读取与校验，完成后由主线程 Adopt；
// 实体背景与菜单主题共用，避免大文件在主线程做整文件哈希与解压准备。
class CBackgroundMapLoadJob final : public IJob
{
	CBackgroundEngineMap m_Map;
	CLayers m_Layers;
	std::string m_MapPath;
	bool m_BackgroundOnly;
	SMapImageUsage m_ImageUsage;
	bool m_Success = false;

protected:
	void Run() override
	{
		const auto Cancelled = [this] { return State() == STATE_ABORTED; };
		m_Success = !Cancelled() && m_Map.Load(m_MapPath.c_str(), IStorage::TYPE_ALL, {.m_Cancelled = Cancelled}) &&
			    m_Layers.InitForTransfer(&m_Map, true, Cancelled) &&
			    m_ImageUsage.Collect(m_Layers, m_BackgroundOnly, this);
	}

public:
	CBackgroundMapLoadJob(IStorage *pStorage, const char *pMapPath, bool BackgroundOnly = false) :
		m_Map(pStorage),
		m_MapPath(pMapPath),
		m_BackgroundOnly(BackgroundOnly)
	{
		Abortable(true);
	}

	const SMapImageUsage &ImageUsage() const { return m_ImageUsage; }
	const std::string &Path() const { return m_MapPath; }
	bool Succeeded() const { return m_Success; }
	void AdoptInto(CMap &Map, CLayers &Layers)
	{
		Map.Adopt(std::move(m_Map), m_Layers);
		Layers = std::exchange(m_Layers, CLayers{});
		m_Success = false;
	}
};

#endif
