#include "workshop_texture_catalog.h"

#include <base/hash.h>

#include <engine/shared/jsonwriter.h>

#include <game/client/components/assets_preview_scale.h>
#include <game/client/components/assets_resource_registry.h>

#include <algorithm>
#include <string_view>
#include <utility>

namespace
{
	const char *String(const json_value &Object, const char *pKey, const char *pDefault = "")
	{
		const json_value *pValue = json_object_get(&Object, pKey);
		return pValue->type == json_string ? json_string_get(pValue) : pDefault;
	}

	std::vector<std::string> ReadTags(const json_value &Entry, const char *pKey)
	{
		std::vector<std::string> vTags;
		const json_value *pTags = json_object_get(&Entry, pKey);
		if(pTags->type == json_array)
		{
			for(unsigned i = 0; i < pTags->u.array.length; ++i)
			{
				const json_value &Tag = (*pTags)[i];
				if(Tag.type == json_string && Tag.u.string.length != 0)
					vTags.emplace_back(json_string_get(&Tag));
			}
		}
		return vTags;
	}

	bool MatchesCategory(std::string_view Name, const SAssetResourceCategory &Category)
	{
		return !Name.empty() && ((Category.m_pWorkshopCategory && Name == Category.m_pWorkshopCategory) ||
						(Category.m_pWorkshopCategoryAlt && Name == Category.m_pWorkshopCategoryAlt) ||
						std::find(Category.m_vWorkshopCategoryAliases.begin(), Category.m_vWorkshopCategoryAliases.end(), Name) != Category.m_vWorkshopCategoryAliases.end());
	}

	void ReadCompactUrls(const json_value &Entry, const std::string &Base, const char *pSuffix, SWorkshopTexture &Texture)
	{
		const char *pExt = String(Entry, "x", "png");
		Texture.m_DownloadUrl = String(Entry, "u");
		if(Texture.m_DownloadUrl.empty() && !Base.empty() && !Texture.m_ContentHash.empty())
			Texture.m_DownloadUrl = Base + Texture.m_ContentHash + "." + pExt;

		Texture.m_PreviewUrl = String(Entry, "i");
		if(!Texture.m_PreviewUrl.empty())
			return;

		const char *pPreviewHash = String(Entry, "w");
		if(pPreviewHash[0] && !Base.empty())
			Texture.m_PreviewUrl = Base + pPreviewHash + ".png" + pSuffix;
		else if(str_comp_nocase(pExt, "map") != 0 && !Texture.m_DownloadUrl.empty())
			Texture.m_PreviewUrl = Texture.m_DownloadUrl + pSuffix;
	}

	// 旧目录可能只提供经 CDN 转码的图片地址，单图贴图可从该地址还原原件。
	std::string OriginalImageUrl(std::string_view Image)
	{
		return std::string(Image.substr(0, Image.find("!/")));
	}

	bool IsMapUrl(std::string_view Url)
	{
		const auto Path = Url.substr(0, Url.find_first_of("?!#"));
		return Path.ends_with(".map");
	}
}

bool SWorkshopTexture::MatchesTag(const char *pFilter) const
{
	return std::any_of(m_vTags.begin(), m_vTags.end(), [pFilter](const std::string &Tag) {
		return str_utf8_find_nocase(Tag.c_str(), pFilter) != nullptr;
	});
}

bool SWorkshopTexture::MatchesDownloadHash(const SHA256_DIGEST &Digest) const
{
	if(m_ContentHash.empty())
		return true;
	char aHashPrefix[13];
	sha256_str(Digest, aHashPrefix, sizeof(aHashPrefix));
	return m_ContentHash == aHashPrefix;
}

bool ParseWorkshopTextureCatalog(const json_value *pRoot, const SAssetResourceCategory &Category,
	std::vector<SWorkshopTexture> &vTextures, char *pError, int ErrorSize)
{
	vTextures.clear();
	if(!pRoot || pRoot->type != json_object)
	{
		str_copy(pError, "Invalid workshop response", ErrorSize);
		return false;
	}
	const json_value *pCode = json_object_get(pRoot, "code");
	if(pCode != &json_value_none && (pCode->type != json_integer || pCode->u.integer != 0))
	{
		str_copy(pError, String(*pRoot, "message", "Workshop api returned error"), ErrorSize);
		return false;
	}

	const json_value *pData = json_object_get(pRoot, "data");
	const bool Compact = pData->type == json_object;
	const json_value *pAssets = Compact ? json_object_get(pData, "assets") : json_object_get(pRoot, "assets");
	if(pAssets == &json_value_none && pData->type == json_array)
		pAssets = pData;
	if(pAssets->type != json_array || (Compact && json_object_get(pData, "base")->type != json_string))
	{
		str_copy(pError, "Workshop asset list is incomplete", ErrorSize);
		return false;
	}
	const std::string Base = Compact ? String(*pData, "base") : "";
	const char *pSuffix = Compact ? String(*pData, "suffix", "!/format/webp") : "";
	for(unsigned i = 0; i < pAssets->u.array.length; ++i)
	{
		const json_value &Entry = (*pAssets)[i];
		if(Entry.type != json_object || !MatchesCategory(String(Entry, Compact ? "c" : "category"), Category))
			continue;
		SWorkshopTexture Texture;
		Texture.m_Id = String(Entry, "id");
		if(Texture.m_Id.empty())
			Texture.m_Id = std::to_string(i);
		Texture.m_Name = String(Entry, Compact ? "n" : "name", Texture.m_Id.c_str());
		Texture.m_Author = String(Entry, Compact ? "a" : "author");
		Texture.m_ContentHash = String(Entry, Compact ? "h" : "content_hash");
		if(Compact && Texture.m_ContentHash.empty())
			continue;
		Texture.m_vTags = ReadTags(Entry, Compact ? "t" : "tags");
		if(Compact)
			ReadCompactUrls(Entry, Base, pSuffix, Texture);
		else
		{
			Texture.m_PreviewUrl = String(Entry, "image_url", String(Entry, "image"));
			Texture.m_DownloadUrl = String(Entry, "download_url");
			if(Texture.m_DownloadUrl.empty() && WorkshopEntityBgAllowsImageUrlFallback(Category.m_pId))
				Texture.m_DownloadUrl = OriginalImageUrl(Texture.m_PreviewUrl);
			if(Category.m_Kind == EAssetResourceKind::MAP_FILE && IsMapUrl(Texture.m_PreviewUrl))
				Texture.m_PreviewUrl.clear();
		}
		if(!Texture.m_DownloadUrl.empty())
			vTextures.push_back(std::move(Texture));
	}
	str_copy(pError, "", ErrorSize);
	return true;
}

void WriteCachedWorkshopTexture(CJsonWriter &Writer, const SWorkshopTexture &Texture, const char *pInstallPath)
{
	Writer.BeginObject();
	Writer.WriteAttribute("id");
	Writer.WriteStrValue(Texture.m_Id.c_str());
	Writer.WriteAttribute("name");
	Writer.WriteStrValue(Texture.m_Name.c_str());
	Writer.WriteAttribute("author");
	Writer.WriteStrValue(Texture.m_Author.c_str());
	Writer.WriteAttribute("preview_url");
	Writer.WriteStrValue(Texture.m_PreviewUrl.c_str());
	Writer.WriteAttribute("download_url");
	Writer.WriteStrValue(Texture.m_DownloadUrl.c_str());
	Writer.WriteAttribute("content_hash");
	Writer.WriteStrValue(Texture.m_ContentHash.c_str());
	Writer.WriteAttribute("tags");
	Writer.BeginArray();
	for(const std::string &Tag : Texture.m_vTags)
		Writer.WriteStrValue(Tag.c_str());
	Writer.EndArray();
	Writer.WriteAttribute("install_path");
	Writer.WriteStrValue(pInstallPath);
	Writer.EndObject();
}

SWorkshopTexture ReadCachedWorkshopTexture(const json_value &Entry, const SAssetResourceCategory &Category)
{
	SWorkshopTexture Texture;
	Texture.m_Id = String(Entry, "id");
	Texture.m_Name = String(Entry, "name");
	Texture.m_Author = String(Entry, "author");
	Texture.m_DownloadUrl = String(Entry, "download_url");
	Texture.m_ContentHash = String(Entry, "content_hash");
	Texture.m_vTags = ReadTags(Entry, "tags");
	if(json_object_get(&Entry, "preview_url")->type == json_string)
		Texture.m_PreviewUrl = String(Entry, "preview_url");
	else
	{
		// 旧缓存剥去了预览变换后缀。优先保留实体背景原有的独立缩略图。
		const char *pImage = String(Entry, "image_url");
		const char *pThumb = String(Entry, "thumb_url");
		const std::string Preview = OriginalImageUrl(pThumb[0] ? pThumb : pImage);
		if(!Preview.empty() && !IsMapUrl(Preview))
			Texture.m_PreviewUrl = Preview + "!/format/webp";
		if(Texture.m_DownloadUrl.empty() && WorkshopEntityBgAllowsImageUrlFallback(Category.m_pId))
			Texture.m_DownloadUrl = OriginalImageUrl(pImage);
	}
	return Texture;
}
