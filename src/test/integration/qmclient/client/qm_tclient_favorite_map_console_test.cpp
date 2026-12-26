#include <engine/shared/config.h>

#include <game/client/components/tclient/tclient.h>

#include <gtest/gtest.h>

#include <string>
#include <string_view>

TEST(QmTClientFavoriteMapConsole, OnlyChangesToExactNamesInvalidateFilteredLists)
{
	qm_tclient_map_data::CFavoriteMaps Maps;
	Maps.Clear();
	Maps.Remove("Mountain");
	EXPECT_EQ(Maps.Revision(), 0u);
	Maps.Add("Mountain");
	Maps.Add("Mountain");
	Maps.Remove("mountain");
	EXPECT_EQ(Maps.Revision(), 1u);
	Maps.Add("mountain");
	EXPECT_EQ(Maps.Revision(), 2u);
	EXPECT_EQ(Maps.Names().size(), 2u);
	const std::string_view Name("Mountain suffix", 8);
	EXPECT_TRUE(Maps.Names().contains(Name));
	Maps.Remove(Name);
	EXPECT_EQ(Maps.Revision(), 3u);
	EXPECT_FALSE(Maps.Names().contains(Name));
	EXPECT_TRUE(Maps.Names().contains("mountain"));
	Maps.Clear();
	Maps.Clear();
	EXPECT_TRUE(Maps.Names().empty());
	EXPECT_EQ(Maps.Revision(), 4u);
}

TEST(QmTClientFavoriteMapConsole, SavedCommandRoundTripsQuotesAndBackslashes)
{
	const char *pName = "Mountain \"Night\" \\ East";
	char aCommand[IConsole::CMDLINE_LENGTH];
	ASSERT_TRUE(qm_tclient_map_data::FormatFavoriteCommand(pName, aCommand));

	std::string Restored;
	auto pConsole = CreateConsole(CFGFLAG_CLIENT);
	pConsole->Register("add_favorite_map", "s[map]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pUser) { *static_cast<std::string *>(pUser) = pResult->GetString(0); }, &Restored, "");
	pConsole->ExecuteLine(aCommand, IConsole::CLIENT_ID_UNSPECIFIED);
	EXPECT_EQ(Restored, pName);
}

TEST(QmTClientFavoriteMapConsole, RejectsNamesThatDoNotFitAfterEscaping)
{
	const std::string Name(IConsole::CMDLINE_LENGTH / 2, '"');
	char aCommand[IConsole::CMDLINE_LENGTH];
	EXPECT_FALSE(qm_tclient_map_data::FormatFavoriteCommand(Name.c_str(), aCommand));
}
