#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_THEME_MAP_PREVIEW_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_THEME_MAP_PREVIEW_H

#include "preview_image_file.h"

#include <base/fs.h>
#include <base/hash.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/image.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>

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

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_THEME_MAP_PREVIEW_H
