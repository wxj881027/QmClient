#include <engine/shared/config.h>

#include <gtest/gtest.h>
#include <test/support/serverbrowser_test_access.h>

#include <memory>
#include <string>

namespace
{
	class ServerBrowserCommunityLoad : public ::testing::Test
	{
	protected:
		std::unique_ptr<CConfig> m_pSavedConfig;
		CServerBrowser m_Browser;
		void SetUp() override
		{
			m_pSavedConfig = std::make_unique<CConfig>(g_Config);
			g_Config.m_QmCustomCommunitiesUrl[0] = '\0';
		}
		void TearDown() override { g_Config = *m_pSavedConfig; }
		void Load(bool HasFinishes, const std::string &Fields, const std::string &IconFields = {})
		{
			const std::string Json = std::string(R"({"communities":[{"id":"custom","name":"Custom","has_finishes":)") +
						 (HasFinishes ? "true" : "false") +
						 R"(,"icon":{"sha256":"0000000000000000000000000000000000000000000000000000000000000000","url":"https://custom.test/icon")" +
						 IconFields + "}" + Fields + "}]}";
			json_value *pInfo = JsonParse(Json.c_str(), Json.size());
			ASSERT_NE(pInfo, nullptr);
			CServerBrowserTestAccess::LoadCommunities(m_Browser, pInfo);
			ASSERT_NE(m_Browser.Community("custom"), nullptr);
		}
	};
}

TEST_F(ServerBrowserCommunityLoad, MissingFinishesDoesNotReplaceValidTopLevelServers)
{
	ASSERT_NO_FATAL_FAILURE(Load(false, R"(,"servers":[{"name":"Current","flagId":1,"servers":{"Race":["127.0.0.1:8301"]}}])"));
	const auto *pCommunity = m_Browser.Community("custom");
	EXPECT_FALSE(pCommunity->HasRanks());
	ASSERT_EQ(pCommunity->Countries().size(), 1U);
	EXPECT_STREQ(pCommunity->Countries()[0].Name(), "Current");
	ASSERT_EQ(pCommunity->Countries()[0].Servers().size(), 1U);
	EXPECT_EQ(pCommunity->Countries()[0].Servers()[0].Address().port, 8301);
}

TEST_F(ServerBrowserCommunityLoad, LegacyIconFieldsRestoreServersAndFinishedMaps)
{
	ASSERT_NO_FATAL_FAILURE(Load(true, "", R"(,"finishes":["Legacy"],"servers":[{"name":"Legacy","flagId":2,"servers":{"LegacyRace":["127.0.0.1:8302"]}}])"));
	const auto *pCommunity = m_Browser.Community("custom");
	EXPECT_EQ(pCommunity->HasRank("Legacy"), CServerInfo::RANK_RANKED);
	EXPECT_EQ(pCommunity->HasRank("Other"), CServerInfo::RANK_UNRANKED);
	ASSERT_EQ(pCommunity->Countries().size(), 1U);
	ASSERT_EQ(pCommunity->Countries()[0].Servers().size(), 1U);
	EXPECT_EQ(pCommunity->Countries()[0].Servers()[0].Address().port, 8302);
}

TEST_F(ServerBrowserCommunityLoad, TopLevelFieldsTakePriorityOverLegacyIconFields)
{
	ASSERT_NO_FATAL_FAILURE(Load(true,
		R"(,"finishes":["Current"],"servers":[{"name":"Current","flagId":1,"servers":{"Race":["127.0.0.1:8301"]}}])",
		R"(,"finishes":["Legacy"],"servers":[{"name":"Legacy","flagId":2,"servers":{"LegacyRace":["127.0.0.1:8302"]}}])"));
	const auto *pCommunity = m_Browser.Community("custom");
	EXPECT_EQ(pCommunity->HasRank("Current"), CServerInfo::RANK_RANKED);
	EXPECT_EQ(pCommunity->HasRank("Legacy"), CServerInfo::RANK_UNRANKED);
	ASSERT_EQ(pCommunity->Countries().size(), 1U);
	ASSERT_EQ(pCommunity->Countries()[0].Servers().size(), 1U);
	EXPECT_EQ(pCommunity->Countries()[0].Servers()[0].Address().port, 8301);
}

TEST_F(ServerBrowserCommunityLoad, ReplacingCommunitiesPreservesExactFirstMatchAndDropsPreviousIds)
{
	ASSERT_NO_FATAL_FAILURE(Load(false, R"(,"servers":[])"));
	const auto Before = m_Browser.CurrentCommunitiesHash();
	EXPECT_EQ(m_Browser.Community("CUSTOM"), nullptr);
	const char *pJson = R"({"communities":[
		{"id":"none","name":"Custom none","has_finishes":false,
		"icon":{"sha256":"0000000000000000000000000000000000000000000000000000000000000000","url":"https://custom.test/icon"},
		"servers":[]},
		{"id":"NONE","name":"Uppercase","has_finishes":false,
		"icon":{"sha256":"1111111111111111111111111111111111111111111111111111111111111111","url":"https://custom.test/upper"},
		"servers":[]}
	]})";
	json_value *pInfo = JsonParse(pJson, str_length(pJson));
	ASSERT_NE(pInfo, nullptr);
	CServerBrowserTestAccess::LoadCommunities(m_Browser, pInfo);
	const auto &vEntries = m_Browser.Communities();
	ASSERT_EQ(vEntries.size(), 3u);
	EXPECT_EQ(m_Browser.Community("none"), &vEntries[0]);
	EXPECT_EQ(m_Browser.Community("NONE"), &vEntries[1]);
	EXPECT_EQ(m_Browser.Community("None"), nullptr);
	EXPECT_EQ(m_Browser.Community("custom"), nullptr);
	EXPECT_NE(m_Browser.CurrentCommunitiesHash(), Before);

	ASSERT_NO_FATAL_FAILURE(Load(false, R"(,"servers":[])"));
	EXPECT_EQ(m_Browser.CurrentCommunitiesHash(), Before);
	EXPECT_EQ(m_Browser.Community("NONE"), nullptr);
	ASSERT_NE(m_Browser.Community("none"), nullptr);
	EXPECT_STREQ(m_Browser.Community("none")->Name(), "None");
}

TEST_F(ServerBrowserCommunityLoad, DuplicateCommunityIdMergesServersAndTypes)
{
	const char *pOfficialJson = R"({"communities":[{
		"id":"away","name":"Away","has_finishes":false,
		"icon":{"sha256":"0000000000000000000000000000000000000000000000000000000000000000","url":"https://official.test/away"},
		"servers":[]
	}]})";
	json_value *pOfficial = JsonParse(pOfficialJson, str_length(pOfficialJson));
	ASSERT_NE(pOfficial, nullptr);
	const char *pCustomJson = R"({"communities":[{
		"id":"away","name":"Away","has_finishes":true,"finishes":["Race"],
		"icon":{"sha256":"1111111111111111111111111111111111111111111111111111111111111111","url":"https://custom.test/away"},
		"servers":[{"name":"BRA","flagId":76,"servers":{"Gores":["127.0.0.1:8310"]}}]
	}]})";
	json_value *pCustom = JsonParse(pCustomJson, str_length(pCustomJson));
	ASSERT_NE(pCustom, nullptr);
	CServerBrowserTestAccess::SetCustomSource(m_Browser, [pCustom](std::vector<json_value *> &vCommunities) {
		const json_value &Communities = (*pCustom)["communities"];
		ASSERT_EQ(Communities.type, json_array);
		vCommunities.insert(vCommunities.end(), Communities.u.array.values, Communities.u.array.values + Communities.u.array.length);
	});
	CServerBrowserTestAccess::LoadCommunities(m_Browser, pOfficial);
	json_value_free(pCustom);

	int AwayCount = 0;
	for(const auto &Community : m_Browser.Communities())
	{
		if(str_comp(Community.Id(), "away") == 0)
			AwayCount++;
	}
	EXPECT_EQ(AwayCount, 1);
	const auto *pCommunity = m_Browser.Community("away");
	ASSERT_NE(pCommunity, nullptr);
	EXPECT_TRUE(pCommunity->HasRanks());
	EXPECT_EQ(pCommunity->HasRank("Race"), CServerInfo::RANK_RANKED);
	ASSERT_EQ(pCommunity->Countries().size(), 1U);
	EXPECT_STREQ(pCommunity->Countries()[0].Name(), "BRA");
	ASSERT_EQ(pCommunity->Countries()[0].Servers().size(), 1U);
	EXPECT_EQ(pCommunity->Countries()[0].Servers()[0].Address().port, 8310);
}
