#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_IMAGE_DECODE_JOB_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_IMAGE_DECODE_JOB_H

#include <engine/image.h>
#include <engine/shared/jobs.h>

#include <memory>
#include <string>

class CDataFileReader;
class IStorage;

// 任务拥有解码后的像素。内嵌图片可依次复用独立的后台地图读取器。
class CMapImageDecodeJob final : public IJob
{
	IStorage *m_pStorage;
	bool m_Trace;

public:
	CMapImageDecodeJob(IStorage *pStorage, const char *pPath, bool Trace);
	~CMapImageDecodeJob() override;
	void Run() override;

	std::string m_Path;
	std::shared_ptr<CDataFileReader> m_pEmbeddedMap;
	std::string m_MapPath;
	int m_MapDataIndex = -1;
	CImageInfo m_Image;
	int m_PngliteIncompatible = 0;
	// 0 表示保留原始分辨率；菜单背景等只用于屏幕渲染的场景可设置上限，
	// 在 worker 内完成缩放，避免主线程和后端处理超大纹理。
	int m_MaxDimension = 0;
	double m_ReadMs = 0.0;
	double m_DecodeMs = 0.0;
};

#endif
