#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_THEME_MAP_PREVIEW_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_THEME_MAP_PREVIEW_H

#include "preview_image_file.h"

#include <base/fs.h>
#include <base/hash.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/image.h>
#include <engine/shared/jobs.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>

#include <string>

// 没有随包封面 png 的地图主题：第一次在主题列表出现时离屏渲染一张预览图，
// 编码为 WebP/PNG 写入 qmclient/cache/themes/previews，后续直接读缓存。
inline constexpr int QM_THEME_MAP_PREVIEW_WIDTH = 320;
inline constexpr int QM_THEME_MAP_PREVIEW_HEIGHT = 160;
inline constexpr int QM_THEME_MAP_PREVIEW_CACHE_VERSION = 2;

inline const char *QmThemeMapPreviewCacheExtension()
{
#if defined(CONF_WEBP)
	return ".webp";
#else
	return ".png";
#endif
}

// 地图路径与修改时间共同构成缓存身份；地图文件被覆盖后自动换新缓存。
inline bool QmBuildThemeMapPreviewCachePath(IStorage *pStorage, const char *pMapPath, char *pOut, size_t OutSize)
{
	if(pStorage == nullptr || pMapPath == nullptr || pMapPath[0] == '\0' || pOut == nullptr || OutSize == 0)
		return false;
	time_t Created = 0;
	time_t Modified = 0;
	// 与实体背景预览一致：只读后端可能没有时间戳，此时退化为路径身份。
	if(fs_is_relative_path(pMapPath))
	{
		for(int Type = IStorage::TYPE_SAVE; Type < pStorage->NumPaths(); ++Type)
		{
			if(pStorage->RetrieveTimes(pMapPath, Type, &Created, &Modified))
				break;
		}
	}
	else
	{
		pStorage->RetrieveTimes(pMapPath, IStorage::TYPE_ABSOLUTE, &Created, &Modified);
	}

	char aIdentity[IO_MAX_PATH_LENGTH + 64];
	str_format(aIdentity, sizeof(aIdentity), "%s|%lld|%d|%dx%d", pMapPath, (long long)Modified,
		QM_THEME_MAP_PREVIEW_CACHE_VERSION, QM_THEME_MAP_PREVIEW_WIDTH, QM_THEME_MAP_PREVIEW_HEIGHT);
	const SHA256_DIGEST Digest = sha256(aIdentity, str_length(aIdentity));
	char aHash[SHA256_MAXSTRSIZE];
	sha256_str(Digest, aHash, sizeof(aHash));
	str_format(pOut, OutSize, "%s/%s%s", qm_storage::CACHE_THEME_PREVIEWS_DIR, aHash, QmThemeMapPreviewCacheExtension());
	return true;
}

inline bool QmSaveThemeMapPreviewImage(IStorage *pStorage, const char *pPath, const CImageInfo &Image)
{
	if(!qm_storage::EnsureFolder(pStorage, qm_storage::CACHE_THEME_PREVIEWS_DIR))
		return false;
	return QmWritePreviewImageFile(pStorage, pPath, Image, str_comp(QmThemeMapPreviewCacheExtension(), ".webp") == 0);
}

// 渲染结果立即移交图形队列。编码只持有一张 320 × 160 缩略图的独立副本，不借用菜单和地图。
class CQmThemeMapPreviewSaveJob final : public IJob
{
	IStorage *m_pStorage;
	std::string m_CachePath;
	CImageInfo m_Image;

	void Run() override
	{
		if(State() != STATE_ABORTED)
			QmSaveThemeMapPreviewImage(m_pStorage, m_CachePath.c_str(), m_Image);
	}

public:
	CQmThemeMapPreviewSaveJob(IStorage &Storage, const std::string &CachePath, const CImageInfo &Image) :
		IJob(EPriority::BACKGROUND),
		m_pStorage(&Storage),
		m_CachePath(CachePath),
		m_Image(Image.DeepCopy())
	{
		Abortable(true);
	}

	~CQmThemeMapPreviewSaveJob() override { m_Image.Free(); }
	bool HasImage() const { return m_Image.m_pData != nullptr; }
};

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_THEME_MAP_PREVIEW_H
