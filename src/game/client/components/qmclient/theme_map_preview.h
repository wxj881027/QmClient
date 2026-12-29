#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_THEME_MAP_PREVIEW_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_THEME_MAP_PREVIEW_H

#include "map_preview_save.h"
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

// 地图路径与修改时间共同构成缓存身份；地图文件被覆盖后自动换新缓存。
inline bool QmBuildThemeMapPreviewCachePath(IStorage *pStorage, const char *pMapPath, char *pOut, size_t OutSize)
{
	if(pStorage == nullptr || pMapPath == nullptr || pMapPath[0] == '\0' || pOut == nullptr || OutSize == 0)
		return false;
	const auto Modified = QmMapPreviewModified(*pStorage, pMapPath);
	char aIdentity[IO_MAX_PATH_LENGTH + 64];
	str_format(aIdentity, sizeof(aIdentity), "%s|%lld|%d|%dx%d", pMapPath, (long long)Modified,
		QM_THEME_MAP_PREVIEW_CACHE_VERSION, QM_THEME_MAP_PREVIEW_WIDTH, QM_THEME_MAP_PREVIEW_HEIGHT);
	const SHA256_DIGEST Digest = sha256(aIdentity, str_length(aIdentity));
	char aHash[SHA256_MAXSTRSIZE];
	sha256_str(Digest, aHash, sizeof(aHash));
	str_format(pOut, OutSize, "%s/%s%s", qm_storage::CACHE_THEME_PREVIEWS_DIR, aHash, QmMapPreviewCacheExtension());
	return true;
}

inline bool QmSaveThemeMapPreviewImage(IStorage *pStorage, const char *pPath, const CImageInfo &Image)
{
	if(!qm_storage::EnsureFolder(pStorage, qm_storage::CACHE_THEME_PREVIEWS_DIR))
		return false;
	return QmWritePreviewImageFile(pStorage, pPath, Image, str_comp(QmMapPreviewCacheExtension(), ".webp") == 0);
}

using CQmThemeMapPreviewSaveJob = CQmMapPreviewSaveJob<QmSaveThemeMapPreviewImage>;

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_THEME_MAP_PREVIEW_H
