#include <base/hash.h>

#include <engine/shared/jsonwriter.h>

#include <game/client/components/assets_resource_registry.h>
#include <game/client/components/qmclient/workshop_texture_catalog.h>

#include <gtest/gtest.h>

#include <memory>
#include <string_view>

namespace
{
	auto Parse(std::string_view Json)
	{
		return std::unique_ptr<json_value, decltype(&json_value_free)>(JsonParse(Json.data(), Json.size()), json_value_free);
	}

	class WorkshopTextureCatalog : public ::testing::Test
	{
	protected:
		std::vector<SWorkshopTexture> m_vTextures;
		char m_aError[128] = "";

		bool Load(std::string_view Json, const char *pCategory)
		{
			const auto pRoot = Parse(Json);
			return ParseWorkshopTextureCatalog(pRoot.get(), *FindAssetResourceCategory(pCategory), m_vTextures, m_aError, sizeof(m_aError));
		}
	};
}

TEST_F(WorkshopTextureCatalog, MapPreviewAndDownloadUseSeparateHashes)
{
	ASSERT_TRUE(Load(R"({"code":0,"data":{"base":"https://cdn/","suffix":"!/format/webp","assets":[
		{"id":"bg","c":"实体层背景图","h":"32d24786bb39","x":"map","w":"9a5f194df21f","t":["Night"]},
		{"id":"hud","c":"HUD","h":"db903f86b16e"}]}})",
		"entity_bg"));
	ASSERT_EQ(m_vTextures.size(), 1u);
	EXPECT_EQ(m_vTextures[0].m_Id, "bg");
	EXPECT_EQ(m_vTextures[0].m_DownloadUrl, "https://cdn/32d24786bb39.map");
	EXPECT_EQ(m_vTextures[0].m_PreviewUrl, "https://cdn/9a5f194df21f.png!/format/webp");
	EXPECT_TRUE(m_vTextures[0].MatchesTag("night"));
}

TEST_F(WorkshopTextureCatalog, ExplicitUrlsKeepTheirQueryAndTransform)
{
	ASSERT_TRUE(Load(R"({"code":0,"data":{"base":"https://cdn/","suffix":"!/format/webp","assets":[
		{"id":"hud","c":"HUD","h":"db903f86b16e","u":"https://files/img.png?key=1","i":"https://image/p!/resize/200?key=2"}]}})",
		"hud"));
	ASSERT_EQ(m_vTextures.size(), 1u);
	EXPECT_EQ(m_vTextures[0].m_DownloadUrl, "https://files/img.png?key=1");
	EXPECT_EQ(m_vTextures[0].m_PreviewUrl, "https://image/p!/resize/200?key=2");
}

TEST_F(WorkshopTextureCatalog, EmptySuffixUsesOriginalPngForPreview)
{
	ASSERT_TRUE(Load(R"({"code":0,"data":{"base":"https://cdn/","suffix":"","assets":[{"id":"a","c":"HUD","h":"db903f86b16e"}]}})", "hud"));
	ASSERT_EQ(m_vTextures.size(), 1u);
	EXPECT_EQ(m_vTextures[0].m_PreviewUrl, "https://cdn/db903f86b16e.png");
}

TEST_F(WorkshopTextureCatalog, StaticCatalogKeepsMapPreviewAndRejectsMapWithoutDownload)
{
	ASSERT_TRUE(Load(R"({"assets":[
		{"id":"a","category":"实体层背景图","image_url":"https://cdn/p.png!/format/webp","download_url":"https://cdn/a.map","tags":["冬"]},
		{"id":"b","category":"实体层背景图","image_url":"https://cdn/p.png"}]})",
		"entity_bg"));
	ASSERT_EQ(m_vTextures.size(), 1u);
	EXPECT_EQ(m_vTextures[0].m_PreviewUrl, "https://cdn/p.png!/format/webp");
	EXPECT_EQ(m_vTextures[0].m_DownloadUrl, "https://cdn/a.map");
	EXPECT_TRUE(m_vTextures[0].MatchesTag("冬"));
}

TEST_F(WorkshopTextureCatalog, ApiErrorWithAssetsTriggersCatalogFallback)
{
	EXPECT_FALSE(Load(R"({"code":12,"message":"unavailable","data":{"base":"https://cdn/","assets":[]}})", "hud"));
	EXPECT_STREQ(m_aError, "unavailable");
}

TEST(WorkshopTextureCache, OldCacheRestoresPreviewSuffixAndKeepsMapDownload)
{
	const auto pRoot = Parse(R"({"image_url":"https://cdn/preview.png","download_url":"https://cdn/bg.map","thumb_url":""})");
	ASSERT_NE(pRoot, nullptr);
	const auto Entry = ReadCachedWorkshopTexture(*pRoot, *FindAssetResourceCategory("entity_bg"));
	EXPECT_EQ(Entry.m_PreviewUrl, "https://cdn/preview.png!/format/webp");
	EXPECT_EQ(Entry.m_DownloadUrl, "https://cdn/bg.map");
}

TEST_F(WorkshopTextureCatalog, CacheRoundTripKeepsExactPreviewTagsAndHash)
{
	ASSERT_TRUE(Load(R"({"code":0,"data":{"base":"https://cdn/","assets":[
		{"id":"hud","c":"HUD","h":"ba7816bf8f01","i":"https://image/p?size=2","t":["ice"]}]}})",
		"hud"));
	ASSERT_EQ(m_vTextures.size(), 1u);
	CJsonStringWriter Writer;
	WriteCachedWorkshopTexture(Writer, m_vTextures[0], "assets/hud/demo.png");
	const auto pRoot = Parse(Writer.GetOutputString());
	ASSERT_NE(pRoot, nullptr);
	const auto Entry = ReadCachedWorkshopTexture(*pRoot, *FindAssetResourceCategory("hud"));
	EXPECT_EQ(Entry.m_DownloadUrl, "https://cdn/ba7816bf8f01.png");
	EXPECT_EQ(Entry.m_PreviewUrl, "https://image/p?size=2");
	EXPECT_TRUE(Entry.MatchesTag("ice"));
	EXPECT_TRUE(Entry.MatchesDownloadHash(sha256("abc", 3)));
	EXPECT_FALSE(Entry.MatchesDownloadHash(sha256("xyz", 3)));
}

TEST_F(WorkshopTextureCatalog, LocalNameDerivesFromCachedInstallPath)
{
	EXPECT_EQ(WorkshopLocalNameFromInstallPath("assets/entities/13.png"), "13");
	EXPECT_EQ(WorkshopLocalNameFromInstallPath("assets/entities/foo.bar.png"), "foo.bar");
	EXPECT_EQ(WorkshopLocalNameFromInstallPath("assets/entities/noext"), "noext");
	EXPECT_EQ(WorkshopLocalNameFromInstallPath("assets\\entities\\nested\\name.png"), "name");
	EXPECT_EQ(WorkshopLocalNameFromInstallPath(""), "");
	EXPECT_EQ(WorkshopLocalNameFromInstallPath(static_cast<const char *>(nullptr)), "");
}
