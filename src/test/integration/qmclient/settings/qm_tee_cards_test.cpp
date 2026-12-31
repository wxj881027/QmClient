#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/SettingsCardDeckLogic.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>
#include <game/client/ui.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace
{
	qm_card_order::CModel LegacyTeeModel()
	{
		qm_card_order::CModel Model;
		Model.LoadMerged(
			"deck:tee-identity|tee|left|0;"
			"deck:tee-skin-options|tee|right|0;"
			"deck:tee-skin-list|tee|full|0;"
			"deck:tee-skin-queue|tee|left|1;"
			"deck:tee-glow|tee|right|1;"
			"qm:skin_appearance|visual|left|0;",
			qm_card_registry::BuildDefaultEntries());
		return Model;
	}
}

TEST(QmTeeCards, DefaultReadingOrderStartsWithSharedEditorAndLibrary)
{
	qm_card_order::CModel Model;
	Model.SetEntries(qm_card_registry::BuildDefaultEntries());
	std::vector<int> vActive;
	const auto &vTeePageIds = qm_card_catalog::CatalogPageStableIds("tee");
	for(const char *pId : vTeePageIds)
	{
		EXPECT_TRUE(qm_card_catalog::HasCardModule(pId)) << pId;
		const int Index = Model.StateIndexForStableId(pId);
		ASSERT_GE(Index, 0) << pId;
		vActive.push_back(Index);
	}
	ASSERT_EQ(vActive.size(), 7u);
	const auto Columns = BuildSettingsCardDeckColumnOrder(Model, "tee", vActive);
	std::vector<std::string> vOrder;
	ForEachSettingsCardDeckVisualOrder(Columns, [&](int Index, int) { vOrder.emplace_back(Model.Entry(Index).m_pStableId); }, 2);
	ASSERT_EQ(vOrder.size(), 7u);
	// 共享编辑器（身份预览）和皮肤库是全宽卡，永远排在最前。
	EXPECT_EQ(vOrder[0], "deck:tee-identity");
	EXPECT_EQ(vOrder[1], "deck:tee-skin-list");
	// 其余卡片由默认瀑布铺满两列：不丢卡、不重复，两列都非空。
	EXPECT_FALSE(Columns[1].empty());
	EXPECT_FALSE(Columns[2].empty());
	for(const char *pId : vTeePageIds)
		EXPECT_EQ(std::count(vOrder.begin(), vOrder.end(), std::string(pId)), 1) << pId;
	const auto &Visual = qm_card_catalog::VisualCardStableIds();
	EXPECT_TRUE(std::none_of(Visual.begin(), Visual.end(), [](const char *pId) { return std::string(pId) == "qm:skin_appearance"; }));
}

TEST(QmTeeCards, GlintReusesTheTeeBuilderOnlyOnTheEffectsPageAndInSearch)
{
	const auto Count = [](const char *pTab) {
		const auto &vCards = qm_card_catalog::CatalogPageStableIds(pTab);
		return std::count(vCards.begin(), vCards.end(), std::string("deck:tee-glint"));
	};
	EXPECT_EQ(Count("tee"), 0);
	EXPECT_EQ(Count("tee-effects"), 1);
	EXPECT_EQ(qm_card_catalog::CardSource("deck:tee-glint").m_Builder, qm_card_catalog::ECardBuilder::TEE);
	EXPECT_EQ(qm_card_catalog::CardSource("deck:tee-glow").m_Builder, qm_card_catalog::ECardBuilder::TEE);
	EXPECT_EQ(qm_card_catalog::CardSource(nullptr).m_Builder, qm_card_catalog::ECardBuilder::NONE);
	EXPECT_FALSE(qm_card_catalog::HasCardModule("deck:unknown-effect"));
}

TEST(QmTeeCards, SearchReturnsTheCardThatOwnsTheEditedSetting)
{
	qm_card_order::CModel Model;
	Model.SetEntries(qm_card_registry::BuildDefaultEntries());
	for(const auto &[pQuery, pExpectedId] : {std::pair{"colors", "deck:tee-identity"}, std::pair{"eyes", "deck:tee-identity"}, std::pair{"recent", "deck:tee-skin-list"}, std::pair{"prefix", "qm:skin_appearance"}, std::pair{"fat", "qm:skin_appearance"}, std::pair{"outline", "qm:skin_appearance"}, std::pair{"qm_team_tee_glow_strength", "deck:tee-glow"}, std::pair{"qm_team_tee_glow_size", "deck:tee-glow"}, std::pair{"qm_glint_hook", "deck:tee-glint"}, std::pair{"qm_jelly_tee", "tclient:visual-effects"}, std::pair{"qm_fake_ctf_flags", "tclient:visual-effects"}, std::pair{"qm_tiny_tees", "tclient:visual-effects"}})
	{
		SCOPED_TRACE(pQuery);
		const auto Results = qm_card_registry::SearchCards(pQuery, Model);
		const auto It = std::find_if(Results.begin(), Results.end(), [&](const auto &Result) { return std::string(Result.m_pStableId) == pExpectedId; });
		ASSERT_NE(It, Results.end());
		const bool Effects = std::string_view(pExpectedId) == "tclient:visual-effects" || std::string_view(pExpectedId) == "deck:tee-glint";
		EXPECT_STREQ(It->m_Target.m_pTab, Effects ? "tee-effects" : "tee");
	}
}

TEST(QmTeeCards, PreviousDefaultLayoutMigratesAndSurvivesReload)
{
	auto Model = LegacyTeeModel();
	ASSERT_TRUE(qm_card_registry::RepairLegacyTeeLayout(Model));
	// 迁移目标就是当前默认布局（瀑布分配结果）：不再维护第二份手写列/序。
	qm_card_order::CModel DefaultModel;
	DefaultModel.SetEntries(qm_card_registry::BuildDefaultEntries());
	for(int Column = 0; Column < 3; ++Column)
		EXPECT_EQ(Model.StableIdOrder("", "tee", Column), DefaultModel.StableIdOrder("", "tee", Column)) << Column;
	EXPECT_FALSE(qm_card_registry::RepairLegacyTeeLayout(Model));
	char aSaved[32768];
	ASSERT_TRUE(Model.Serialize(aSaved, sizeof(aSaved)));
	qm_card_order::CModel Reloaded;
	ASSERT_TRUE(Reloaded.LoadMerged(aSaved, qm_card_registry::BuildDefaultEntries()));
	EXPECT_FALSE(qm_card_registry::RepairLegacyTeeLayout(Reloaded));
	for(int Column = 0; Column < 3; ++Column)
		EXPECT_EQ(Reloaded.StableIdOrder("", "tee", Column), Model.StableIdOrder("", "tee", Column));
}

TEST(QmTeeCards, CustomCardPlacementSurvivesTheAppearanceCardMove)
{
	auto Model = LegacyTeeModel();
	Model.Move("deck:tee-identity", 2, 1);
	const auto FullBefore = Model.StableIdOrder("deck:", "tee", 0);
	const auto LeftBefore = Model.StableIdOrder("deck:", "tee", 1);
	const auto RightBefore = Model.StableIdOrder("deck:", "tee", 2);
	ASSERT_TRUE(qm_card_registry::RepairLegacyTeeLayout(Model));
	EXPECT_EQ(Model.StableIdOrder("deck:", "tee", 0), FullBefore);
	EXPECT_EQ(Model.StableIdOrder("deck:", "tee", 1), LeftBefore);
	EXPECT_EQ(Model.StableIdOrder("deck:", "tee", 2), RightBefore);
	const int Appearance = Model.FindByStableId("qm:skin_appearance");
	ASSERT_GE(Appearance, 0);
	EXPECT_STREQ(Model.Entry(Appearance).m_pDefaultTab, "tee");
	EXPECT_FALSE(qm_card_registry::RepairLegacyTeeLayout(Model));
}

TEST(QmTeeCards, ExistingCustomizationWithinTeeIsNotMovedAgain)
{
	qm_card_order::CModel Model;
	Model.SetEntries(qm_card_registry::BuildDefaultEntries());
	Model.Move("qm:skin_appearance", 0, 0);
	const auto FullBefore = Model.StableIdOrder("", "tee", 0);
	EXPECT_FALSE(qm_card_registry::RepairLegacyTeeLayout(Model));
	EXPECT_EQ(Model.StableIdOrder("", "tee", 0), FullBefore);
}

TEST(QmTeeCards, EmoteWheelConsumesTheEventBeforePageScrolling)
{
	CScrollWheelOwnership Ownership;
	char Page = 0;
	char Slider = 0;
	const CUIRect Track{20.0f, 30.0f, 600.0f, 44.0f};
	for(const float RawDelta : {120.0f, -120.0f})
	{
		SCOPED_TRACE(RawDelta);
		Ownership.BeginFrame(RawDelta > 0.0f ? 1 : 2, RawDelta, false);
		QmRegisterWheelOwnerCandidate(Ownership, {&Page, EUiWheelOwnerPriority::PAGE, {0.0f, 0.0f, 800.0f, 600.0f}, true}, Track.Center(), true);
		QmRegisterWheelOwnerCandidate(Ownership, {&Slider, EUiWheelOwnerPriority::COMPOSITE_CONTROL, Track, true}, Track.Center(), true);
		float WheelDelta = 0.0f;
		ASSERT_TRUE(QmTryConsumeWheel(Ownership, &Slider, &WheelDelta));
		const int Current = RawDelta > 0.0f ? 0 : NUM_EMOTES - 1;
		EXPECT_EQ(StepTeeEmoteSlider(Current, WheelDelta > 0.0f ? -1 : 1), RawDelta > 0.0f ? NUM_EMOTES - 1 : 0);
		EXPECT_FALSE(QmTryConsumeWheel(Ownership, &Page, &WheelDelta));
		EXPECT_FALSE(QmTryConsumeWheel(Ownership, &Slider, &WheelDelta));
	}
}

TEST(QmTeeCards, WheelOutsideEmoteTrackRemainsAvailableToThePage)
{
	CScrollWheelOwnership Ownership;
	char Page = 0;
	char Slider = 0;
	const CUIRect Track{20.0f, 30.0f, 600.0f, 44.0f};
	const vec2 Pointer(Track.x + 10.0f, Track.y + Track.h + 10.0f);
	Ownership.BeginFrame(1, -120.0f, false);
	QmRegisterWheelOwnerCandidate(Ownership, {&Page, EUiWheelOwnerPriority::PAGE, {0.0f, 0.0f, 800.0f, 600.0f}, true}, Pointer, true);
	QmRegisterWheelOwnerCandidate(Ownership, {&Slider, EUiWheelOwnerPriority::COMPOSITE_CONTROL, Track, true}, Pointer, true);
	float WheelDelta = 0.0f;
	EXPECT_FALSE(QmTryConsumeWheel(Ownership, &Slider, &WheelDelta));
	ASSERT_TRUE(QmTryConsumeWheel(Ownership, &Page, &WheelDelta));
	EXPECT_FLOAT_EQ(WheelDelta, -120.0f);
}
