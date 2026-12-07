#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/SettingsCardDeckLogic.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <iterator>
#include <string>
#include <vector>

namespace
{
	const std::vector<const char *> s_vTeeIds = {
		"deck:tee-identity",
		"deck:tee-skin-options",
		"deck:tee-skin-list",
		"deck:tee-skin-queue",
		"deck:tee-glow",
		"qm:skin_appearance",
	};

	constexpr const char *s_pModernTeeLayout =
		"deck:tee-skin-list|modern-tee|right|0;"
		"deck:tee-identity|modern-tee|right|1;"
		"deck:tee-glow|modern-tee|left|0;"
		"deck:tee-skin-options|modern-tee|left|1;"
		"deck:tee-skin-queue|modern-tee-effects|right|0;"
		"qm:skin_appearance|modern-tee-effects|right|1;";

	std::array<std::vector<std::string>, 3> DeckColumns(const qm_card_order::CModel &Model, const char *pTab, const std::vector<const char *> &vStableIds)
	{
		std::vector<int> vActive;
		for(const char *pStableId : vStableIds)
		{
			const int Index = Model.StateIndexForStableId(pStableId);
			EXPECT_GE(Index, 0) << pStableId;
			if(Index >= 0)
				vActive.push_back(Index);
		}
		const auto aIndices = BuildSettingsCardDeckColumnOrder(Model, pTab, vActive);
		std::array<std::vector<std::string>, 3> aIds;
		for(size_t Column = 0; Column < aIndices.size(); ++Column)
			for(const int Index : aIndices[Column])
				aIds[Column].emplace_back(Model.Entry(Index).m_pStableId);
		return aIds;
	}

	void ExpectBefore(const std::vector<std::string> &vIds, const char *pFirst, const char *pSecond)
	{
		const auto First = std::find(vIds.begin(), vIds.end(), pFirst);
		const auto Second = std::find(vIds.begin(), vIds.end(), pSecond);
		ASSERT_NE(First, vIds.end()) << pFirst;
		ASSERT_NE(Second, vIds.end()) << pSecond;
		EXPECT_LT(std::distance(vIds.begin(), First), std::distance(vIds.begin(), Second));
	}
}

TEST(QmCardTabRecovery, TeeCardsReappearInTheLegacyDeckProjection)
{
	qm_card_order::CModel Model;
	ASSERT_TRUE(Model.LoadMerged(s_pModernTeeLayout, qm_card_registry::BuildDefaultEntries()));
	const auto Before = DeckColumns(Model, "tee", s_vTeeIds);
	for(const auto &Column : Before)
		EXPECT_TRUE(Column.empty());

	ASSERT_TRUE(qm_card_registry::RepairRemovedModernTabs(Model));
	const auto After = DeckColumns(Model, "tee", s_vTeeIds);
	EXPECT_EQ(After[0].size() + After[1].size() + After[2].size(), s_vTeeIds.size());
	for(const char *pStableId : s_vTeeIds)
	{
		const int Index = Model.StateIndexForStableId(pStableId);
		ASSERT_GE(Index, 0);
		EXPECT_STREQ(Model.Entry(Index).m_pDefaultTab, "tee");
	}
}

TEST(QmCardTabRecovery, GeneralGraphicsAndSoundCardsReturnToTheirLegacyPageProjections)
{
	struct SPageCase
	{
		const char *m_pStableId;
		const char *m_pLegacyTab;
		const char *m_pSaved;
	};
	const SPageCase aCases[] = {
		{"deck:general-game", "general", "deck:general-game|modern-features-game|full|0;"},
		{"deck:graphics-display", "graphics", "deck:graphics-display|modern-visual-graphics|right|0;"},
		{"deck:sound-toggle", "sound", "deck:sound-toggle|modern-sound|left|0;"},
	};
	for(const auto &Case : aCases)
	{
		SCOPED_TRACE(Case.m_pStableId);
		qm_card_order::CModel Model;
		ASSERT_TRUE(Model.LoadMerged(Case.m_pSaved, qm_card_registry::BuildDefaultEntries()));
		const auto Before = DeckColumns(Model, Case.m_pLegacyTab, {Case.m_pStableId});
		for(const auto &Column : Before)
			EXPECT_TRUE(Column.empty());

		ASSERT_TRUE(qm_card_registry::RepairRemovedModernTabs(Model));
		const auto After = DeckColumns(Model, Case.m_pLegacyTab, {Case.m_pStableId});
		EXPECT_EQ(After[0].size() + After[1].size() + After[2].size(), 1u);
	}
}

TEST(QmCardTabRecovery, RecoveryPreservesCustomColumnsAndEachSourceColumnsRelativeOrder)
{
	qm_card_order::CModel Model;
	ASSERT_TRUE(Model.LoadMerged(s_pModernTeeLayout, qm_card_registry::BuildDefaultEntries()));
	ASSERT_TRUE(qm_card_registry::RepairRemovedModernTabs(Model));

	const auto Columns = DeckColumns(Model, "tee", s_vTeeIds);
	EXPECT_TRUE(Columns[0].empty());
	EXPECT_EQ(Columns[1], (std::vector<std::string>{"deck:tee-glow", "deck:tee-skin-options"}));
	ASSERT_EQ(Columns[2].size(), 4u);
	ExpectBefore(Columns[2], "deck:tee-skin-list", "deck:tee-identity");
	ExpectBefore(Columns[2], "deck:tee-skin-queue", "qm:skin_appearance");
}

TEST(QmCardTabRecovery, RepeatedRecoveryAndSavingReloadingKeepTheSameDeckProjection)
{
	const auto vDefaults = qm_card_registry::BuildDefaultEntries();
	qm_card_order::CModel Model;
	ASSERT_TRUE(Model.LoadMerged(s_pModernTeeLayout, vDefaults));
	ASSERT_TRUE(qm_card_registry::RepairRemovedModernTabs(Model));
	const auto Before = DeckColumns(Model, "tee", s_vTeeIds);
	char aSaved[32768];
	ASSERT_TRUE(Model.Serialize(aSaved, sizeof(aSaved)));

	EXPECT_FALSE(qm_card_registry::RepairRemovedModernTabs(Model));
	EXPECT_FALSE(qm_card_registry::RepairRemovedModernTabs(Model));
	char aRepeated[32768];
	ASSERT_TRUE(Model.Serialize(aRepeated, sizeof(aRepeated)));
	EXPECT_STREQ(aRepeated, aSaved);

	qm_card_order::CModel Reloaded;
	ASSERT_TRUE(Reloaded.LoadMerged(aSaved, vDefaults));
	EXPECT_FALSE(qm_card_registry::RepairRemovedModernTabs(Reloaded));
	EXPECT_EQ(DeckColumns(Reloaded, "tee", s_vTeeIds), Before);
	char aReloaded[32768];
	ASSERT_TRUE(Reloaded.Serialize(aReloaded, sizeof(aReloaded)));
	EXPECT_STREQ(aReloaded, aSaved);
}

TEST(QmCardTabRecovery, ValidLegacyPlacementsRemainUnchangedWhileAnotherCardRecovers)
{
	qm_card_order::CModel Model;
	ASSERT_TRUE(Model.LoadMerged(
		"deck:tee-skin-list|tee|right|0;"
		"deck:tee-skin-options|tee|right|1;"
		"deck:tee-identity|modern-tee|left|0;"
		"deck:general-game|graphics|full|0;",
		qm_card_registry::BuildDefaultEntries()));
	const auto TeeRightBefore = Model.StableIdOrder("", "tee", 2);
	const int MovedGameIndex = Model.StateIndexForStableId("deck:general-game");
	ASSERT_GE(MovedGameIndex, 0);
	const int GameColumnBefore = Model.Entry(MovedGameIndex).m_Column;
	const int GameOrderBefore = Model.Entry(MovedGameIndex).m_OrderInColumn;

	ASSERT_TRUE(qm_card_registry::RepairRemovedModernTabs(Model));
	EXPECT_EQ(Model.StableIdOrder("", "tee", 2), TeeRightBefore);
	const int GameIndexAfter = Model.StateIndexForStableId("deck:general-game");
	ASSERT_GE(GameIndexAfter, 0);
	EXPECT_STREQ(Model.Entry(GameIndexAfter).m_pDefaultTab, "graphics");
	EXPECT_EQ(Model.Entry(GameIndexAfter).m_Column, GameColumnBefore);
	EXPECT_EQ(Model.Entry(GameIndexAfter).m_OrderInColumn, GameOrderBefore);
	EXPECT_EQ(DeckColumns(Model, "tee", {"deck:tee-identity"})[1], (std::vector<std::string>{"deck:tee-identity"}));
}

TEST(QmCardTabRecovery, UnknownRegistryIdsAndNonModernTabNamesAreNotReassigned)
{
	auto vDefaults = qm_card_registry::BuildDefaultEntries();
	// 扩展模块条目通过真实载入保留下来，验证修复不会改写注册表不认识的 ID。
	vDefaults.push_back({"external:layout-placeholder", "extension", 2, 0});
	qm_card_order::CModel Model;
	ASSERT_TRUE(Model.LoadMerged(
		"external:layout-placeholder|modern-extension|right|0;"
		"deck:sound-volume|personal-audio|full|0;"
		"deck:graphics-icons|modernity-theme|left|0;",
		vDefaults));
	ASSERT_GE(Model.StateIndexForStableId("external:layout-placeholder"), 0);
	char aBefore[32768];
	ASSERT_TRUE(Model.Serialize(aBefore, sizeof(aBefore)));

	EXPECT_FALSE(qm_card_registry::RepairRemovedModernTabs(Model));
	char aAfter[32768];
	ASSERT_TRUE(Model.Serialize(aAfter, sizeof(aAfter)));
	EXPECT_STREQ(aAfter, aBefore);
}

TEST(QmCardTabRecovery, SavedVisualChatBubbleAppearsInChatPage)
{
	for(const char *pSaved : {
		    "qm:chat_bubble|visual|left|0;",
		    "qm:chat_bubble|visual|right|5;",
		    "qm:chat_bubble|visual|full|0;",
	    })
	{
		SCOPED_TRACE(pSaved);
		qm_card_order::CModel Model;
		ASSERT_TRUE(Model.LoadMerged(pSaved, qm_card_registry::BuildDefaultEntries()));
		const auto &vChatIds = qm_card_catalog::CatalogPageStableIds("appearance-chat");
		const auto Before = DeckColumns(Model, "appearance-chat", vChatIds);
		// 气泡卡保存的是视觉页归属：修复前聊天页不应出现它，其余卡片保持默认两列。
		for(const auto &Column : Before)
			EXPECT_EQ(std::count(Column.begin(), Column.end(), "qm:chat_bubble"), 0);
		size_t ExpectedBeforeCards = 0;
		for(const char *pStableId : vChatIds)
			if(std::string(pStableId) != "qm:chat_bubble")
				++ExpectedBeforeCards;
		EXPECT_EQ(Before[0].size() + Before[1].size() + Before[2].size(), ExpectedBeforeCards);

		ASSERT_TRUE(qm_card_registry::RepairLegacyChatBubbleTab(Model));
		const auto After = DeckColumns(Model, "appearance-chat", vChatIds);
		// 修复只把气泡卡追加到"默认所在列"的末尾，其他列顺序不变。
		const qm_card_order::SEntry *pBubblePlacement = qm_card_registry::FindDefaultPlacement("qm:chat_bubble");
		ASSERT_NE(pBubblePlacement, nullptr);
		const size_t BubbleColumn = static_cast<size_t>(pBubblePlacement->m_Column);
		for(size_t Column = 0; Column < After.size(); ++Column)
		{
			auto vExpected = Before[Column];
			if(Column == BubbleColumn)
				vExpected.emplace_back("qm:chat_bubble");
			EXPECT_EQ(After[Column], vExpected) << Column;
		}
		const auto Visual = DeckColumns(Model, "visual", qm_card_catalog::VisualCardStableIds());
		for(const auto &Column : Visual)
			EXPECT_EQ(std::count(Column.begin(), Column.end(), "qm:chat_bubble"), 0);
	}
}

TEST(QmCardTabRecovery, ChatBubbleRepairPreservesOtherCardsCustomOrder)
{
	qm_card_order::CModel Model;
	ASSERT_TRUE(Model.LoadMerged(
		"qm:chat_bubble|visual|right|5;"
		"qm:camera_view|visual|right|0;"
		"qm:focus_mode|visual|right|6;"
		"deck:appearance-chat-preview|appearance-chat|left|0;"
		"deck:appearance-chat-settings|appearance-chat|left|1;",
		qm_card_registry::BuildDefaultEntries()));
	const auto VisualBefore = DeckColumns(Model, "visual", qm_card_catalog::VisualCardStableIds());
	const auto ChatBefore = DeckColumns(Model, "appearance-chat", qm_card_catalog::CatalogPageStableIds("appearance-chat"));
	const auto GeneralBefore = Model.StableIdOrder("", "general", 1);

	ASSERT_TRUE(qm_card_registry::RepairLegacyChatBubbleTab(Model));
	EXPECT_EQ(DeckColumns(Model, "visual", qm_card_catalog::VisualCardStableIds()), VisualBefore);
	const auto ChatAfter = DeckColumns(Model, "appearance-chat", qm_card_catalog::CatalogPageStableIds("appearance-chat"));
	// 气泡卡进入的是它默认所在的那一列，且追加在末尾；其他列保持用户自定顺序。
	const qm_card_order::SEntry *pBubblePlacement = qm_card_registry::FindDefaultPlacement("qm:chat_bubble");
	ASSERT_NE(pBubblePlacement, nullptr);
	const size_t BubbleColumn = static_cast<size_t>(pBubblePlacement->m_Column);
	for(size_t Column = 0; Column < ChatAfter.size(); ++Column)
	{
		auto vExpected = ChatBefore[Column];
		if(Column == BubbleColumn)
			vExpected.emplace_back("qm:chat_bubble");
		EXPECT_EQ(ChatAfter[Column], vExpected) << Column;
	}
	EXPECT_EQ(Model.StableIdOrder("", "general", 1), GeneralBefore);
}

TEST(QmCardTabRecovery, ChatBubbleAlreadyInChatKeepsUserPlacement)
{
	qm_card_order::CModel Model;
	ASSERT_TRUE(Model.LoadMerged("qm:chat_bubble|appearance-chat|right|0;", qm_card_registry::BuildDefaultEntries()));
	char aBefore[32768];
	ASSERT_TRUE(Model.Serialize(aBefore, sizeof(aBefore)));
	const uint64_t Revision = Model.LayoutRevision();

	EXPECT_FALSE(qm_card_registry::RepairLegacyChatBubbleTab(Model));
	EXPECT_EQ(Model.LayoutRevision(), Revision);
	char aAfter[32768];
	ASSERT_TRUE(Model.Serialize(aAfter, sizeof(aAfter)));
	EXPECT_STREQ(aAfter, aBefore);
}

TEST(QmCardTabRecovery, ChatBubbleRepairSurvivesReloadAndSearchTargetsChat)
{
	const auto vDefaults = qm_card_registry::BuildDefaultEntries();
	qm_card_order::CModel Model;
	ASSERT_TRUE(Model.LoadMerged("qm:chat_bubble|visual|right|5;", vDefaults));
	ASSERT_TRUE(qm_card_registry::RepairLegacyChatBubbleTab(Model));
	const uint64_t Revision = Model.LayoutRevision();
	EXPECT_FALSE(qm_card_registry::RepairLegacyChatBubbleTab(Model));
	EXPECT_EQ(Model.LayoutRevision(), Revision);
	char aSaved[32768];
	ASSERT_TRUE(Model.Serialize(aSaved, sizeof(aSaved)));

	qm_card_order::CModel Reloaded;
	ASSERT_TRUE(Reloaded.LoadMerged(aSaved, vDefaults));
	EXPECT_FALSE(qm_card_registry::RepairLegacyChatBubbleTab(Reloaded));
	EXPECT_EQ(DeckColumns(Reloaded, "appearance-chat", qm_card_catalog::CatalogPageStableIds("appearance-chat")),
		DeckColumns(Model, "appearance-chat", qm_card_catalog::CatalogPageStableIds("appearance-chat")));
	const auto Results = qm_card_registry::SearchCards("qm_chat_bubble", Reloaded);
	const auto It = std::find_if(Results.begin(), Results.end(), [](const auto &Result) {
		return std::string(Result.m_pStableId) == "qm:chat_bubble";
	});
	ASSERT_NE(It, Results.end());
	EXPECT_STREQ(It->m_Target.m_pTab, "appearance-chat");
}

TEST(QmCardTabRecovery, SavedKeyBindsMovesToControlsAfterExistingCards)
{
	const auto vDefaults = qm_card_registry::BuildDefaultEntries();
	const auto &vControlIds = qm_card_catalog::ControlsCardStableIds();
	const qm_card_order::SEntry *pPlacement = qm_card_registry::FindDefaultPlacement("qm:key_binds");
	ASSERT_NE(pPlacement, nullptr);
	ASSERT_STREQ(pPlacement->m_pDefaultTab, "controls");
	for(const char *pSaved : {
		    "qm:key_binds|function|left|0;",
		    "qm:key_binds|function|right|5;",
		    "qm:key_binds|function|full|0;",
	    })
	{
		SCOPED_TRACE(pSaved);
		qm_card_order::CModel Model;
		ASSERT_TRUE(Model.LoadMerged(pSaved, vDefaults));
		const auto Before = DeckColumns(Model, "controls", vControlIds);
		for(const auto &Column : Before)
			EXPECT_EQ(std::count(Column.begin(), Column.end(), "qm:key_binds"), 0);

		ASSERT_TRUE(qm_card_registry::RepairLegacyKeyBindsTab(Model));
		const auto After = DeckColumns(Model, "controls", vControlIds);
		// 迁入卡追加到默认列末尾，控制页其他卡片与原有列序保持不变。
		auto Expected = Before;
		Expected[static_cast<size_t>(pPlacement->m_Column)].emplace_back("qm:key_binds");
		EXPECT_EQ(After, Expected);
		const int Index = Model.FindByStableId("qm:key_binds");
		ASSERT_GE(Index, 0);
		EXPECT_STREQ(Model.Entry(Index).m_pDefaultTab, "controls");
	}
}

TEST(QmCardTabRecovery, KeyBindsInControlsKeepsPlacementAndRepairSurvivesReload)
{
	const auto vDefaults = qm_card_registry::BuildDefaultEntries();
	qm_card_order::CModel AlreadyInControls;
	ASSERT_TRUE(AlreadyInControls.LoadMerged("qm:key_binds|controls|right|0;", vDefaults));
	char aBefore[32768];
	ASSERT_TRUE(AlreadyInControls.Serialize(aBefore, sizeof(aBefore)));
	const uint64_t Revision = AlreadyInControls.LayoutRevision();
	EXPECT_FALSE(qm_card_registry::RepairLegacyKeyBindsTab(AlreadyInControls));
	EXPECT_EQ(AlreadyInControls.LayoutRevision(), Revision);
	char aAfter[32768];
	ASSERT_TRUE(AlreadyInControls.Serialize(aAfter, sizeof(aAfter)));
	EXPECT_STREQ(aAfter, aBefore);

	qm_card_order::CModel Model;
	ASSERT_TRUE(Model.LoadMerged("qm:key_binds|function|left|0;", vDefaults));
	ASSERT_TRUE(qm_card_registry::RepairLegacyKeyBindsTab(Model));
	char aSaved[32768];
	ASSERT_TRUE(Model.Serialize(aSaved, sizeof(aSaved)));
	qm_card_order::CModel Reloaded;
	ASSERT_TRUE(Reloaded.LoadMerged(aSaved, vDefaults));
	EXPECT_FALSE(qm_card_registry::RepairLegacyKeyBindsTab(Reloaded));
	EXPECT_EQ(DeckColumns(Reloaded, "controls", qm_card_catalog::ControlsCardStableIds()),
		DeckColumns(Model, "controls", qm_card_catalog::ControlsCardStableIds()));

	const auto Results = qm_card_registry::SearchCards("Gap aim rescue", Reloaded);
	const auto It = std::find_if(Results.begin(), Results.end(), [](const auto &Result) {
		return Result.m_pStableId != nullptr && std::string(Result.m_pStableId) == "qm:key_binds";
	});
	ASSERT_NE(It, Results.end());
	EXPECT_STREQ(It->m_Target.m_pTab, "controls");
}

TEST(QmCardTabRecovery, BindStatusHudSearchResolvesTheDdraceHudCard)
{
	qm_card_order::CModel Model;
	Model.LoadMerged("", qm_card_registry::BuildDefaultEntries());
	const auto &vHudPageIds = qm_card_catalog::CatalogPageStableIds("appearance-hud");
	const auto Columns = DeckColumns(Model, "appearance-hud", vHudPageIds);
	// 默认列由瀑布分配：HUD 页卡片必须铺满两列（不再出现"左列空一半、右列溢出"），
	// 并且每张卡都恰好出现一次。
	EXPECT_TRUE(Columns[0].empty());
	EXPECT_EQ(Columns[1].size() + Columns[2].size(), vHudPageIds.size());
	EXPECT_FALSE(Columns[1].empty());
	EXPECT_FALSE(Columns[2].empty());
	for(const char *pStableId : vHudPageIds)
	{
		int Occurrences = 0;
		for(const auto &Column : Columns)
			Occurrences += static_cast<int>(std::count(Column.begin(), Column.end(), std::string(pStableId)));
		EXPECT_EQ(Occurrences, 1) << pStableId;
	}
	EXPECT_FALSE(qm_card_catalog::HasCardModule("qm:bind_status_hud"));
	const auto &HudIds = qm_card_catalog::HudCardStableIds();
	EXPECT_TRUE(std::none_of(HudIds.begin(), HudIds.end(), [](const char *pId) { return std::string(pId) == "qm:bind_status_hud"; }));
	for(const char *pQuery : {"DDRace HUD Pro", "Show key stuck status", "cl_showhud_key_status_sync"})
	{
		SCOPED_TRACE(pQuery);
		const auto Results = qm_card_registry::SearchCards(pQuery, Model);
		const auto It = std::find_if(Results.begin(), Results.end(), [](const auto &Result) {
			return std::string(Result.m_pStableId) == "deck:appearance-hud-ddrace";
		});
		ASSERT_NE(It, Results.end());
		EXPECT_STREQ(It->m_Target.m_pTab, "appearance-hud");
		EXPECT_STREQ(It->m_Target.m_pStableId, "deck:appearance-hud-ddrace");
	}
}

TEST(QmCardTabRecovery, BindStatusHudSavedInQmHudKeepsTheHostPlacement)
{
	const auto Defaults = qm_card_registry::BuildDefaultEntries();
	qm_card_order::CModel Model;
	ASSERT_TRUE(Model.LoadMerged(
		"qm:bind_status_hud|hud|left|0;qm:debug_graph|hud|left|1;"
		"deck:appearance-hud-main|appearance-hud|right|0;"
		"deck:appearance-hud-ddrace|appearance-hud|right|1;",
		Defaults));
	const auto BeforeSource = DeckColumns(Model, "hud", qm_card_catalog::HudCardStableIds());
	const auto BeforeTarget = DeckColumns(Model, "appearance-hud", qm_card_catalog::CatalogPageStableIds("appearance-hud"));
	ASSERT_TRUE(qm_card_registry::RepairLegacyBindStatusHudTab(Model));
	const int AliasIndex = Model.FindByStableId("qm:bind_status_hud");
	ASSERT_GE(AliasIndex, 0);
	EXPECT_STREQ(Model.Entry(AliasIndex).m_pDefaultTab, "appearance-hud");
	EXPECT_EQ(DeckColumns(Model, "appearance-hud", qm_card_catalog::CatalogPageStableIds("appearance-hud")), BeforeTarget);
	EXPECT_EQ(DeckColumns(Model, "hud", qm_card_catalog::HudCardStableIds()), BeforeSource);
	const uint64_t Revision = Model.LayoutRevision();
	EXPECT_FALSE(qm_card_registry::RepairLegacyBindStatusHudTab(Model));
	EXPECT_EQ(Model.LayoutRevision(), Revision);
	char aSaved[32768];
	ASSERT_TRUE(Model.Serialize(aSaved, sizeof(aSaved)));
	qm_card_order::CModel Reloaded;
	ASSERT_TRUE(Reloaded.LoadMerged(aSaved, Defaults));
	EXPECT_FALSE(qm_card_registry::RepairLegacyBindStatusHudTab(Reloaded));
	EXPECT_EQ(DeckColumns(Reloaded, "appearance-hud", qm_card_catalog::CatalogPageStableIds("appearance-hud")), BeforeTarget);
	const auto *pDefault = qm_card_registry::FindByStableId("qm:bind_status_hud");
	ASSERT_NE(pDefault, nullptr);
	const auto Target = qm_card_registry::ResolveCardNavigationTarget(*pDefault, Reloaded);
	EXPECT_STREQ(Target.m_pTab, "appearance-hud");
	EXPECT_STREQ(Target.m_pStableId, "deck:appearance-hud-ddrace");
}

TEST(QmCardTabRecovery, BindStatusHudAlreadyInAppearanceHudKeepsUserPlacement)
{
	qm_card_order::CModel Model;
	ASSERT_TRUE(Model.LoadMerged("qm:bind_status_hud|appearance-hud|left|0;", qm_card_registry::BuildDefaultEntries()));
	char aBefore[32768];
	ASSERT_TRUE(Model.Serialize(aBefore, sizeof(aBefore)));
	const uint64_t Revision = Model.LayoutRevision();
	EXPECT_FALSE(qm_card_registry::RepairLegacyBindStatusHudTab(Model));
	EXPECT_EQ(Model.LayoutRevision(), Revision);
	char aAfter[32768];
	ASSERT_TRUE(Model.Serialize(aAfter, sizeof(aAfter)));
	EXPECT_STREQ(aAfter, aBefore);
}

TEST(QmCardTabRecovery, RetiredCardsFollowTheSavedHostWithoutRenderingAnotherCard)
{
	qm_card_order::CModel Model;
	const auto vDefaults = qm_card_registry::BuildDefaultEntries();
	ASSERT_TRUE(Model.LoadMerged("tclient:cursor|tclient|full|0;deck:controls-mouse|controls|right|0;", vDefaults));
	ASSERT_TRUE(qm_card_registry::RepairMisplacedCardTabs(Model));
	const auto aColumns = DeckColumns(Model, "controls", qm_card_catalog::CatalogPageStableIds("controls"));
	ASSERT_FALSE(aColumns[2].empty());
	EXPECT_EQ(aColumns[2].front(), "deck:controls-mouse");

	struct SCase
	{
		const char *m_pAlias;
		const char *m_pHost;
		const char *m_pTab;
	};
	const SCase aCases[] = {
		{"qm:steam", "deck:general-client", "general"},
		{"tclient:execute-on-join", "deck:ddnet-miscellaneous", "ddnet"},
		{"tclient:visual-nameplates", "deck:appearance-name-plate-settings", "appearance-name-plate"},
		{"tclient:cursor", "deck:controls-mouse", "controls"},
		{"qm:tooltip", "deck:graphics-interaction", "graphics-visual"},
		{"deck:tclient-chat-binds-kaomoji", "deck:tclient-bind-wheel-editor", "tclient-bind-wheel"},
		{"deck:tclient-chat-binds-warlist", "deck:tclient-bind-wheel-editor", "tclient-bind-wheel"},
		{"deck:tclient-chat-binds-other", "deck:tclient-bind-wheel-editor", "tclient-bind-wheel"},
		{"qm:bind_status_hud", "deck:appearance-hud-ddrace", "appearance-hud"},
		{"deck:controls-voting", "deck:controls-miscellaneous", "controls"},
		{"tclient:auto-reply", "qm:qiafen", "qm-social"},
	};
	for(const auto &Case : aCases)
	{
		SCOPED_TRACE(Case.m_pAlias);
		const auto *pAlias = qm_card_registry::FindByStableId(Case.m_pAlias);
		ASSERT_NE(pAlias, nullptr);
		EXPECT_GE(Model.FindByStableId(Case.m_pAlias), 0);
		EXPECT_FALSE(qm_card_catalog::HasCardModule(Case.m_pAlias));
		const auto Target = qm_card_registry::ResolveCardNavigationTarget(*pAlias, Model);
		EXPECT_STREQ(Target.m_pTab, Case.m_pTab);
		EXPECT_STREQ(Target.m_pStableId, Case.m_pHost);
		const auto vResults = qm_card_registry::SearchCards(pAlias->m_pTitle, Model);
		EXPECT_EQ(std::count_if(vResults.begin(), vResults.end(), [&Case](const auto &Result) {
			return str_comp(Result.m_pStableId, Case.m_pHost) == 0;
		}), 1);
	}
}

TEST(QmCardTabRecovery, ReorganizedTabsRestoreSavedCardsOnceAtTheirNewWidths)
{
	const auto vDefaults = qm_card_registry::BuildDefaultEntries();
	qm_card_order::CModel Model;
	ASSERT_TRUE(Model.LoadMerged(
		"qm:appearance_preset|visual|right|0;"
		"qm:weapon_animation|visual|left|0;"
		"qm:voice|hud|full|0;"
		"qm:coords|hud|right|0;"
		"qm:gores|function|left|0;"
		"qm:mini_features|function|right|0;"
		"tclient:tee-trails|tclient|full|0;"
		"tclient:font|tclient|right|0;"
		"tclient:visual-font-cursor|tclient|left|0;"
		"deck:tclient-configs-actions|tclient-configs|left|0;"
		"deck:graphics-icons|graphics-visual|right|0;"
		"deck:graphics-theme|graphics-visual|right|1;",
		vDefaults));
	ASSERT_TRUE(qm_card_registry::RepairMisplacedCardTabs(Model));

	struct SMove
	{
		const char *m_pStableId;
		const char *m_pTab;
		bool m_FullWidth = false;
	};
	const SMove aMoves[] = {
		{"qm:appearance_preset", "graphics-visual", true},
		{"qm:weapon_animation", "tee-effects"},
		{"qm:voice", "qm-social"},
		{"qm:coords", "appearance-name-plate"},
		{"qm:gores", "qm-gameplay"},
		{"qm:mini_features", "qm-tools"},
		{"tclient:tee-trails", "tee-effects"},
		{"tclient:font", "graphics-visual"},
		{"deck:tclient-configs-actions", "controls-configs", true},
	};
	for(const auto &Move : aMoves)
	{
		SCOPED_TRACE(Move.m_pStableId);
		const auto aColumns = DeckColumns(Model, Move.m_pTab, qm_card_catalog::CatalogPageStableIds(Move.m_pTab));
		const auto Occurrences = [&](int Column) { return std::count(aColumns[Column].begin(), aColumns[Column].end(), Move.m_pStableId); };
		EXPECT_EQ(Occurrences(0), Move.m_FullWidth ? 1 : 0);
		EXPECT_EQ(Occurrences(0) + Occurrences(1) + Occurrences(2), 1);
	}
	const auto Graphics = DeckColumns(Model, "graphics-visual", qm_card_catalog::CatalogPageStableIds("graphics-visual"));
	ASSERT_FALSE(Graphics[0].empty());
	EXPECT_EQ(Graphics[0].front(), "qm:appearance_preset");
	ExpectBefore(Graphics[2], "deck:graphics-icons", "deck:graphics-theme");
	for(int Column = 0; Column < 3; ++Column)
	{
		EXPECT_TRUE(Model.ColumnIndices("tclient", Column).empty());
		EXPECT_TRUE(Model.ColumnIndices("function", Column).empty());
		EXPECT_TRUE(Model.ColumnIndices("tclient-configs", Column).empty());
	}
	char aSaved[32768];
	ASSERT_TRUE(Model.Serialize(aSaved, sizeof(aSaved)));
	qm_card_order::CModel Reloaded;
	ASSERT_TRUE(Reloaded.LoadMerged(aSaved, vDefaults));
	EXPECT_FALSE(qm_card_registry::RepairMisplacedCardTabs(Reloaded));
	char aReloaded[32768];
	ASSERT_TRUE(Reloaded.Serialize(aReloaded, sizeof(aReloaded)));
	EXPECT_STREQ(aSaved, aReloaded);
}
