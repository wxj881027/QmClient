#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_WORKSHOP_TEXTURE_CATALOG_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_WORKSHOP_TEXTURE_CATALOG_H

#include <engine/shared/json.h>

#include <string>
#include <string_view>
#include <vector>

// 从安装路径取本地扫描名：去掉目录前缀与最后一个扩展名。
// 工坊缓存重载时没有保存 local_name，必须用同一规则还原，否则缓存条目的
// 本地卡身份、下载完成回迁与删除状态都会对不上。
inline std::string_view WorkshopLocalNameFromInstallPath(std::string_view InstallPath)
{
	const size_t SlashPos = InstallPath.find_last_of("/\\");
	if(SlashPos != std::string_view::npos)
		InstallPath.remove_prefix(SlashPos + 1);
	const size_t DotPos = InstallPath.find_last_of('.');
	if(DotPos != std::string_view::npos)
		InstallPath = InstallPath.substr(0, DotPos);
	return InstallPath;
}

inline std::string WorkshopLocalNameFromInstallPath(const char *pInstallPath)
{
	return pInstallPath != nullptr ? std::string(WorkshopLocalNameFromInstallPath(std::string_view(pInstallPath))) : std::string();
}

class CJsonWriter;
struct SAssetResourceCategory;
struct SHA256_DIGEST;

struct SWorkshopTexture
{
	std::string m_Id;
	std::string m_Name;
	std::string m_Author;
	std::string m_DownloadUrl;
	std::string m_PreviewUrl;
	std::string m_ContentHash;
	std::vector<std::string> m_vTags;

	bool MatchesTag(const char *pFilter) const;
	bool MatchesDownloadHash(const SHA256_DIGEST &Digest) const;
};

bool ParseWorkshopTextureCatalog(const json_value *pRoot, const SAssetResourceCategory &Category,
	std::vector<SWorkshopTexture> &vTextures, char *pError, int ErrorSize);
void WriteCachedWorkshopTexture(CJsonWriter &Writer, const SWorkshopTexture &Texture, const char *pInstallPath);
SWorkshopTexture ReadCachedWorkshopTexture(const json_value &Entry, const SAssetResourceCategory &Category);

#endif
