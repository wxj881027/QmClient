#include <game/client/components/qmclient/skin_name_index.h>
#include <game/client/skin.h>

#include <gtest/gtest.h>

#include <string>
#include <unordered_map>

TEST(QmSkinNameIndex, PreparedIdentityFindsTheSameContainerAcrossCaseAndRehash)
{
	std::unordered_map<std::string, int, SSkinNameHash, SSkinNameEqual> Skins;
	Skins.emplace("ÄSkin", 7);
	Skins.emplace("Default", 11);
	char aLower[256];
	for(const char *pName : {"äskin", "ÄSKIN", "default", "DEFAULT"})
	{
		const SSkinNameLookup Lookup{pName, CSkinNameIndex::WriteKey(pName, aLower)};
		ASSERT_EQ(Skins.find(Lookup), Skins.find(pName));
		ASSERT_NE(Skins.find(Lookup), Skins.end());
		Skins.reserve(Skins.bucket_count() * 2);
		EXPECT_EQ(Skins.find(Lookup), Skins.find(pName));
	}
	EXPECT_EQ(Skins.find(SSkinNameLookup{"missing", "missing"}), Skins.end());
}

TEST(QmSkinNameIndex, FindsCanonicalNameIgnoringCase)
{
	CSkinNameIndex Index;
	ASSERT_TRUE(Index.Add("M_buoumao"));

	EXPECT_STREQ(Index.Find("m_buoumao"), "M_buoumao");
	EXPECT_STREQ(Index.Find("M_BUOUMAO"), "M_buoumao");
	EXPECT_EQ(Index.Find("missing"), nullptr);
}

TEST(QmSkinNameIndex, HigherPriorityVariantReplacesExistingName)
{
	CSkinNameIndex Index;
	ASSERT_TRUE(Index.Add("m_buoumao", 0));
	ASSERT_TRUE(Index.Add("M_buoumao", 1));

	EXPECT_STREQ(Index.Find("m_buoumao"), "M_buoumao");
	EXPECT_STREQ(Index.Find("M_buoumao"), "M_buoumao");
}

TEST(QmSkinNameIndex, PrefixUpdateIdentifiesTheBaseSkinDespiteDifferentFilenameCase)
{
	EXPECT_STREQ(CSkinNameIndex::WithoutPrefix("Kitty_X_Ninja", "kitty"), "X_Ninja");
	EXPECT_STREQ(CSkinNameIndex::WithoutPrefix("Kitty_x_ninja", "kitty"), "x_ninja");
	EXPECT_EQ(CSkinNameIndex::WithoutPrefix("kitty_x_ninja", "coala"), nullptr);
	EXPECT_EQ(CSkinNameIndex::WithoutPrefix("catkitty_x_ninja", "kitty"), nullptr);
	EXPECT_EQ(CSkinNameIndex::WithoutPrefix("kittycat_x_ninja", "kitty"), nullptr);
	EXPECT_EQ(CSkinNameIndex::WithoutPrefix("kitty_", "kitty"), nullptr);
	EXPECT_EQ(CSkinNameIndex::WithoutPrefix("_x_ninja", ""), nullptr);
}

TEST(QmSkinNameIndex, EqualPriorityKeepsFirstCanonicalName)
{
	CSkinNameIndex Index;
	ASSERT_TRUE(Index.Add("M_buoumao", 1));
	EXPECT_FALSE(Index.Add("m_buoumao", 1));

	EXPECT_STREQ(Index.Find("m_buoumao"), "M_buoumao");
}

TEST(QmSkinNameIndex, MixedCaseReplacesLowercaseAtSamePriority)
{
	CSkinNameIndex Index;
	ASSERT_TRUE(Index.Add("alpha_skin", 1));
	ASSERT_TRUE(Index.Add("Alpha_Skin", 1));

	EXPECT_STREQ(Index.Find("ALPHA_SKIN"), "Alpha_Skin");
}

TEST(QmSkinNameIndex, UnicodeNamesUseTheSameCaseFoldedIdentity)
{
	CSkinNameIndex Index;
	ASSERT_TRUE(Index.Add("ÄSkin"));

	EXPECT_STREQ(Index.Find("äskin"), "ÄSkin");
}

TEST(QmSkinNameIndex, KeysMatchUtf8FoldingAcrossAsciiAndBufferBoundaries)
{
	EXPECT_TRUE(CSkinNameIndex::Key(nullptr).empty());
	for(const std::string &Name : {std::string(), std::string("Qa_12-!Z"), std::string("ABCÄK夢"),
		    std::string(254, 'A') + "Ä", std::string(255, 'X'), std::string(256, 'Q')})
	{
		char aExpected[256];
		str_utf8_tolower(Name.c_str(), aExpected, sizeof(aExpected));
		EXPECT_EQ(CSkinNameIndex::Key(Name.c_str()), aExpected);
	}
	const SSkinNameHash Hash;
	const SSkinNameEqual Equal;
	EXPECT_TRUE(Equal("KitTy", "kitty"));
	EXPECT_EQ(Hash("KitTy"), Hash("kitty"));
	EXPECT_TRUE(Equal("原样", "原样"));
	EXPECT_FALSE(Equal("a", "b"));
}

TEST(QmSkinNameIndex, ManagedNameRechecksPrefixAndCallerStorage)
{
	CManagedSkinNames Names;
	char aName[MAX_SKIN_LENGTH] = "ÄSkin";
	const auto &First = Names.Prepare(aName, "kitty");
	EXPECT_EQ(First.m_PrefixedName, "kitty_ÄSkin");
	EXPECT_EQ(First.m_Key, CSkinNameIndex::Key("äskin"));
	str_copy(aName, "default");
	EXPECT_EQ(Names.Prepare(aName, "kitty").m_PrefixedName, "kitty_default");
	EXPECT_EQ(Names.Prepare(aName, "santa").m_PrefixedName, "santa_default");
	EXPECT_TRUE(Names.Prepare(aName, "").m_PrefixedName.empty());
}

TEST(QmSkinNameIndex, ManagedKeysFollowCatalogReplacementsAndHashCollisions)
{
	CManagedSkinNames Names;
	CSkinNameIndex Catalog;
	ASSERT_TRUE(Catalog.Add("Skin"));
	const auto &Entry = Names.Prepare("skin", "test");
	EXPECT_STREQ(Catalog.FindByKey(Entry.m_Key), "Skin");
	Catalog.Clear();
	EXPECT_EQ(Catalog.FindByKey(Entry.m_Key), nullptr);
	ASSERT_TRUE(Catalog.Add("SKIN"));
	EXPECT_STREQ(Catalog.FindByKey(Entry.m_Key), "SKIN");

	for(int Pass = 0; Pass < 2; ++Pass)
	{
		for(int i = 0; i < 600; ++i)
		{
			const std::string Name = "PlayerSkin_" + std::to_string(i);
			const auto &Current = Names.Prepare(Name.c_str(), "event");
			EXPECT_EQ(Current.m_PrefixedName, "event_" + Name);
			EXPECT_EQ(Current.m_Key, CSkinNameIndex::Key(Name.c_str()));
		}
	}
}

TEST(QmSkinNameIndex, ReusedNameBufferStillChecksFilenameAndLength)
{
	char aName[MAX_SKIN_LENGTH + 1];
	for(int Pass = 0; Pass < 2; ++Pass)
	{
		for(const char *pName : {"normal", "猫猫", "", "cOn.png", "aux", "LPT²", "a/b", "a..", " a", "a  b", "a ", "normal"})
		{
			str_copy(aName, pName);
			EXPECT_EQ(CSkin::IsValidName(aName), str_valid_filename(pName)) << pName;
		}
		str_copy(aName, std::string(MAX_SKIN_LENGTH - 1, 'Z').c_str());
		EXPECT_TRUE(CSkin::IsValidName(aName));
		aName[MAX_SKIN_LENGTH - 1] = 'Z';
		aName[MAX_SKIN_LENGTH] = '\0';
		EXPECT_FALSE(CSkin::IsValidName(aName));
	}
}

TEST(QmSkinNameIndex, ManyValidNamesNeverAdmitInvalidOnes)
{
	for(int i = 0; i < 1024; ++i)
	{
		const std::string Name = "skin" + std::to_string(i);
		EXPECT_TRUE(CSkin::IsValidName(Name.c_str()));
		EXPECT_FALSE(CSkin::IsValidName((Name + "/").c_str()));
	}
}

TEST(QmSkinNameIndex, RemoveUsesCaseFoldedIdentity)
{
	CSkinNameIndex Index;
	ASSERT_TRUE(Index.Add("M_buoumao"));

	Index.Remove("m_BUOUMAO");

	EXPECT_EQ(Index.Find("M_buoumao"), nullptr);
}

TEST(QmSkinNameIndex, CaseInsensitiveMapFindsExistingContainerForEitherCase)
{
	std::unordered_map<std::string, int, SSkinNameHash, SSkinNameEqual> Entries;
	Entries.emplace("m_buoumao", 1);

	const auto Entry = Entries.find("M_buoumao");
	ASSERT_NE(Entry, Entries.end());
	EXPECT_EQ(Entry->second, 1);
	EXPECT_EQ(Entries.size(), 1u);
}
