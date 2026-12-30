#include <engine/shared/config.h>

#include <game/client/components/qmclient/map_library_component.h>

#include <gtest/gtest.h>

#include <string>

TEST(QmTClientFavoriteMapConsole, RevisionsTrackMemberChangesIncludingSameLengthReplacement)
{
	qm_tclient_map_data::CFavoriteMaps Favorites;
	const uint64_t Empty = Favorites.Revision();
	Favorites.Clear();
	Favorites.Remove("Missing");
	EXPECT_EQ(Favorites.Revision(), Empty);
	Favorites.Add("First");
	const uint64_t First = Favorites.Revision();
	EXPECT_NE(First, Empty);
	Favorites.Add("First");
	EXPECT_EQ(Favorites.Revision(), First);
	Favorites.Remove("First");
	Favorites.Add("Other");
	EXPECT_NE(Favorites.Revision(), First);
	ASSERT_EQ(Favorites.Entries().size(), 1u);
	EXPECT_EQ(*Favorites.Entries().begin(), "Other");
	const uint64_t BeforeClear = Favorites.Revision();
	Favorites.Clear();
	EXPECT_NE(Favorites.Revision(), BeforeClear);
	EXPECT_TRUE(Favorites.Entries().empty());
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
