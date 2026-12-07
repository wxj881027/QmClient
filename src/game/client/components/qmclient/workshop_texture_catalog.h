#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_WORKSHOP_TEXTURE_CATALOG_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_WORKSHOP_TEXTURE_CATALOG_H

#include <engine/shared/json.h>

#include <string>
#include <vector>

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
