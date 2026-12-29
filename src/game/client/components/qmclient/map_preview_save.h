#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_PREVIEW_SAVE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_PREVIEW_SAVE_H

#include "preview_image_file.h"

#include <base/fs.h>
#include <base/str.h>

#include <engine/image.h>
#include <engine/shared/jobs.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>

#include <ctime>
#include <string>
#include <utility>

// 相对路径按存储顺序探测，只有绝对路径可以直接使用 TYPE_ABSOLUTE。
// 只读后端可能不提供时间戳，沿用原有的路径身份。
inline time_t QmMapPreviewModified(IStorage &Storage, const char *pPath)
{
	time_t Created = 0;
	time_t Modified = 0;
	if(fs_is_relative_path(pPath))
	{
		for(int Type = IStorage::TYPE_SAVE; Type < Storage.NumPaths(); ++Type)
			if(Storage.RetrieveTimes(pPath, Type, &Created, &Modified))
				break;
	}
	else
		Storage.RetrieveTimes(pPath, IStorage::TYPE_ABSOLUTE, &Created, &Modified);
	return Modified;
}

inline const char *QmMapPreviewCacheExtension()
{
#if defined(CONF_WEBP)
	return ".webp";
#else
	return ".png";
#endif
}

inline constexpr const char *QM_ENTITY_BG_PREVIEW_DIR = "qmclient/cache/maps/previews/entity_bg";

inline bool QmSaveEntityBgPreviewImage(IStorage *pStorage, const char *pPath, const CImageInfo &Image)
{
	if(!pStorage || !pPath || !pPath[0] || !qm_storage::EnsureFolder(pStorage, QM_ENTITY_BG_PREVIEW_DIR))
		return false;
	return QmWritePreviewImageFile(pStorage, pPath, Image, str_comp(QmMapPreviewCacheExtension(), ".webp") == 0);
}

// 只借用存储接口。主线程立即交出读回图像，后台编码持有独立的缩略图和对应的缓存路径。
template<bool (*Save)(IStorage *, const char *, const CImageInfo &)>
class CQmMapPreviewSaveJob final : public IJob
{
	IStorage &m_Storage;
	std::string m_CachePath;
	COwnedImage m_Image;

	void Run() override
	{
		COwnedImage Image(std::move(m_Image));
		if(State() != STATE_ABORTED && Image.Image().m_pData)
			Save(&m_Storage, m_CachePath.c_str(), Image.Image());
	}

public:
	CQmMapPreviewSaveJob(IStorage &Storage, const std::string &CachePath, const CImageInfo &Image) :
		IJob(EPriority::BACKGROUND),
		m_Storage(Storage),
		m_CachePath(CachePath),
		m_Image(Image.DeepCopy())
	{
		Abortable(true);
	}

	bool HasImage() const { return m_Image.Image().m_pData != nullptr; }
};

using CQmEntityBgMapPreviewSaveJob = CQmMapPreviewSaveJob<QmSaveEntityBgPreviewImage>;

#endif
