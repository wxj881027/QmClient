#include <game/client/QmUi/QmCardOrderModel.h>
#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/cards/QmProfilesLayout.h>
#include <game/client/components/tclient/skinprofiles.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <algorithm>
#include <cmath>
#include <string>

TEST(QmProfileCard, LegacySplitLayoutLoadsOneFullWidthProfileCard)
{
	qm_card_order::CModel Model;
	Model.LoadMerged("deck:tclient-profiles-actions|tclient-profiles|left|0;deck:tclient-profiles-options|tclient-profiles|right|0;deck:tclient-profiles-list|tclient-profiles|left|1;", qm_card_registry::BuildDefaultEntries());
	EXPECT_EQ(Model.StableIdOrder("deck:", "tclient-profiles", 0), (std::vector<std::string>{"deck:tclient-profiles"}));
	EXPECT_TRUE(Model.StableIdOrder("deck:", "tclient-profiles", 1).empty());
	EXPECT_TRUE(Model.StableIdOrder("deck:", "tclient-profiles", 2).empty());
	EXPECT_LT(Model.FindByStableId("deck:tclient-profiles-actions"), 0);
	EXPECT_LT(Model.FindByStableId("deck:tclient-profiles-options"), 0);
	EXPECT_LT(Model.FindByStableId("deck:tclient-profiles-list"), 0);
}

TEST(QmProfileCard, IdentityPhraseAndAssetSearchResolveTheUnifiedCard)
{
	qm_card_order::CModel Model;
	Model.SetEntries(qm_card_registry::BuildDefaultEntries());
	for(const char *pQuery : {"身份", "语录", "身份组合", "绑定到本体"})
	{
		SCOPED_TRACE(pQuery);
		const auto Results = qm_card_registry::SearchCards(pQuery, Model);
		const auto Result = std::find_if(Results.begin(), Results.end(), [](const auto &Item) { return std::string(Item.m_pStableId) == "deck:tclient-profiles"; });
		ASSERT_NE(Result, Results.end());
		EXPECT_STREQ(Result->m_Target.m_pStableId, "deck:tclient-profiles");
		EXPECT_STREQ(Result->m_Target.m_pTab, "tclient-profiles");
	}
}

TEST(QmProfilesPageLayout, WideWidthUsesInlineHeroAndSplitWorkspace)
{
	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(1000.0f);
	const qm_profiles_layout::SProfilesPageLayout Layout = qm_profiles_layout::ResolveProfilesPageLayout(1000.0f, Metrics, 6);

	EXPECT_TRUE(Layout.m_HeroInline);
	EXPECT_TRUE(Layout.m_WorkspaceSplit);
	EXPECT_GT(Layout.m_GalleryWidth, 0.0f);
	EXPECT_GT(Layout.m_InspectorWidth, 0.0f);
	EXPECT_NEAR(Layout.m_GalleryWidth + Layout.m_Gap + Layout.m_InspectorWidth, 1000.0f, 0.01f);
	EXPECT_EQ(Layout.m_GalleryColumns, ui_token::tclient::profiles::GALLERY_COLUMNS);
	EXPECT_EQ(Layout.m_VisibleProfileRows, ui_token::tclient::profiles::GALLERY_VISIBLE_ROWS);
}

TEST(QmProfilesPageLayout, NarrowWidthStacksPanelsWithoutNegativeGeometry)
{
	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(420.0f);
	const qm_profiles_layout::SProfilesPageLayout Layout = qm_profiles_layout::ResolveProfilesPageLayout(420.0f, Metrics, 2);

	EXPECT_FALSE(Layout.m_HeroInline);
	EXPECT_FALSE(Layout.m_WorkspaceSplit);
	EXPECT_FLOAT_EQ(Layout.m_GalleryWidth, 420.0f);
	EXPECT_FLOAT_EQ(Layout.m_InspectorWidth, 420.0f);
	EXPECT_GT(Layout.m_GalleryBaseHeight, 0.0f);
	EXPECT_GT(Layout.m_InspectorBaseHeight, 0.0f);
	EXPECT_EQ(Layout.m_GalleryColumns, 2);
	EXPECT_EQ(Layout.m_VisibleProfileRows, 1);
}

TEST(QmProfilesPageLayout, EmptyGalleryKeepsAStableDropTargetAtTinyWidths)
{
	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(80.0f);
	const qm_profiles_layout::SProfilesPageLayout Layout = qm_profiles_layout::ResolveProfilesPageLayout(80.0f, Metrics, 0);

	EXPECT_FALSE(Layout.m_HeroInline);
	EXPECT_FALSE(Layout.m_WorkspaceSplit);
	EXPECT_FLOAT_EQ(Layout.m_GalleryWidth, 80.0f);
	EXPECT_FLOAT_EQ(Layout.m_InspectorWidth, 80.0f);
	EXPECT_EQ(Layout.m_GalleryColumns, 1);
	EXPECT_EQ(Layout.m_VisibleProfileRows, 0);
	EXPECT_GT(Layout.m_GalleryBaseHeight, 0.0f);
	EXPECT_TRUE(std::isfinite(Layout.m_GalleryBaseHeight));
	EXPECT_TRUE(std::isfinite(Layout.m_InspectorBaseHeight));
}

TEST(QmProfileFields, LegacyEmptyFieldsAreNotIncluded)
{
	const unsigned Fields = ProfileFieldsFromLegacy(-1, -1, -2, -1, "", "", "");
	EXPECT_EQ(Fields, PROFILE_FIELD_NONE);
	EXPECT_FALSE((Fields & PROFILE_FIELD_NAME) != 0);
	EXPECT_FALSE((Fields & PROFILE_FIELD_CLAN) != 0);
	EXPECT_FALSE((Fields & PROFILE_FIELD_SKIN) != 0);
	EXPECT_FALSE((Fields & PROFILE_FIELD_FLAG) != 0);
	EXPECT_FALSE((Fields & PROFILE_FIELD_EMOTE) != 0);
}

TEST(QmProfileFields, LegacyColorsWithoutSkinStayColorOnly)
{
	const unsigned Fields = ProfileFieldsFromLegacy(1, 2, -2, -1, "", "", "");
	EXPECT_TRUE((Fields & PROFILE_FIELD_COLORS) != 0);
	EXPECT_FALSE((Fields & PROFILE_FIELD_SKIN) != 0);
}

TEST(QmProfileFields, DisplayTitleUsesTheLabelWithoutAnEnabledName)
{
	CProfile Profile;
	str_copy(Profile.m_Name, "Stored name");
	EXPECT_STREQ(ProfileDisplayTitle(Profile, "Identity"), "Identity");
	str_copy(Profile.m_Label, "Night mode");
	EXPECT_STREQ(ProfileDisplayTitle(Profile, "Identity"), "Night mode");
	Profile.Set(PROFILE_FIELD_NAME, true);
	EXPECT_STREQ(ProfileDisplayTitle(Profile, "Identity"), "Night mode");
	Profile.m_Label[0] = '\0';
	EXPECT_STREQ(ProfileDisplayTitle(Profile, "Identity"), "Stored name");
}

TEST(QmProfileFields, EnabledEmptyClanAndSkinHaveExplicitValues)
{
	CProfile Profile;
	EXPECT_EQ(Profile.AppliedClan(), nullptr);
	EXPECT_EQ(Profile.AppliedSkin(), nullptr);
	Profile.Set(PROFILE_FIELD_CLAN, true);
	Profile.Set(PROFILE_FIELD_SKIN, true);
	EXPECT_STREQ(Profile.AppliedClan(), "");
	EXPECT_STREQ(Profile.AppliedSkin(), "default");
}

TEST(QmProfileFields, ExplicitClanClearIsDistinctFromUnset)
{
	CProfile Profile;
	EXPECT_FALSE(Profile.Has(PROFILE_FIELD_CLAN));
	EXPECT_FALSE(Profile.Has(PROFILE_FIELD_CLAN_CLEAR));

	Profile.Set(PROFILE_FIELD_CLAN, true);
	Profile.SetClanClear(true);
	EXPECT_TRUE(Profile.Has(PROFILE_FIELD_CLAN_CLEAR));
	EXPECT_FALSE(Profile.Has(PROFILE_FIELD_CLAN));

	Profile.Set(PROFILE_FIELD_CLAN, true);
	Profile.SetClanClear(false);
	EXPECT_TRUE(Profile.Has(PROFILE_FIELD_CLAN));
	EXPECT_FALSE(Profile.Has(PROFILE_FIELD_CLAN_CLEAR));
}

TEST(QmProfileFields, AtomToggleNeverCapturesCurrentTeeValues)
{
	CProfile Empty;
	SetProfileAtomEnabled(Empty, EProfileAtom::CLAN, true);
	EXPECT_STREQ(Empty.m_Clan, "");
	SetProfileAtomEnabled(Empty, EProfileAtom::FLAG, true);
	EXPECT_EQ(Empty.m_CountryFlag, -2);
	SetProfileAtomEnabled(Empty, EProfileAtom::EMOTE, true);
	EXPECT_EQ(Empty.m_Emote, -1);

	SetProfileAtomEnabled(Empty, EProfileAtom::SKIN, true);
	EXPECT_TRUE(Empty.Has(PROFILE_FIELD_SKIN));
	EXPECT_STREQ(Empty.m_SkinName, "");
	EXPECT_FALSE(Empty.Has(PROFILE_FIELD_COLORS));

	CProfile Saved;
	str_copy(Saved.m_SkinName, "greyfox");
	Saved.m_BodyColor = 123;
	Saved.m_FeetColor = 456;
	SetProfileAtomEnabled(Saved, EProfileAtom::SKIN, true);
	SetProfileAtomEnabled(Saved, EProfileAtom::SKIN, false);
	SetProfileAtomEnabled(Saved, EProfileAtom::SKIN, true);
	EXPECT_STREQ(Saved.m_SkinName, "greyfox");
	EXPECT_TRUE(Saved.Has(PROFILE_FIELD_SKIN));
	EXPECT_TRUE(Saved.Has(PROFILE_FIELD_COLORS));
	EXPECT_EQ(Saved.m_BodyColor, 123);
	EXPECT_EQ(Saved.m_FeetColor, 456);
}
