// 卡片目录 stableId 清单与查询：纯数据，不依赖 UI/菜单，
// 便于 testrunner 等目标在不链接 game-client 的情况下校验 HasCardModule。
#include <base/system.h>

#include <engine/shared/config.h>

#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>

#include <algorithm>
#include <map>
#include <vector>

namespace qm_card_catalog
{
	namespace
	{
		// 分类页的卡片清单（stableId 与 QmCardRegistry 的默认 Placement 表同源）。
		// 页面从这里取"该有哪些卡"，卡片实现则分派到对应的卡片模块文件。
		const std::vector<const char *> s_vVisualCards = {
			"qm:appearance_preset",
			"qm:focus_mode",
			"qm:camera_view",
			"qm:spectator_mode",
			"qm:weapon_animation",
			"qm:streamer",
			"qm:collision_hitbox",
			"qm:water_hammer",
		};

		const std::vector<const char *> s_vFunctionCards = {
			"qm:gores_actor",
			"qm:gores",
			"qm:emoticons",
			"qm:better_scoreboard",
			"qm:mini_features",
			"qm:self_kill_protection",
			"qm:fast_practice",
			"qm:ime",
			"qm:jump_hint",
			"qm:weapon_trajectory",
			"qm:friend_notify",
			"qm:block_words",
			"qm:translate",
			"qm:qiafen",
			"qm:pie_menu",
			"qm:map_upload",
			"qm:hj_assist",
			"qm:solo_split",
			"qm:steam",
		};

		const std::vector<const char *> s_vHudCards = {
			"qm:dummy_miniview",
			"qm:coords",
			"qm:player_stats",
			"qm:debug_graph",
			"qm:input_overlay",
			"qm:hud_notifications",
			"qm:voice",
			"qm:dynamic_island",
			"qm:lyrics",
			"qm:background_3d",
			"qm:gores_drown_board",
		};

		const std::vector<const char *> s_vBindCards = {
			"qm:bind_editor",
			"qm:bind_overview",
		};

		const std::vector<const char *> s_vNameplateCards = {
			"deck:appearance-name-plate-settings",
			"deck:appearance-name-plate-text",
			"deck:appearance-name-plate-hook-strength",
			"deck:appearance-name-plate-key-presses",
			"tclient:visual-nameplates",
		};

		const std::vector<const char *> s_vTeeCards = {
			"deck:tee-identity",
			"deck:tee-skin-list",
			"deck:tee-skin-options",
			"deck:tee-skin-queue",
			"qm:skin_appearance",
			"qm:skin_transition",
			"deck:tee-glow",
			"tclient:rainbow",
			"tclient:tee-trails",
		};

		const std::vector<const char *> s_vTitleCards = {
			"deck:qmclient-contributors-title",
		};

		const std::vector<const char *> s_vControlsCards = {
			"deck:controls-mouse",
			"deck:controls-controller",
			"qm:key_binds",
			"deck:controls-movement",
			"deck:controls-weapon",
			"deck:controls-voting",
			"deck:controls-chat",
			"deck:controls-dummy",
			"deck:controls-miscellaneous",
			"deck:controls-fast-practice",
			"deck:controls-custom",
			"tclient:cursor",
		};

		const std::vector<const char *> s_vGeneralCards = {
			"deck:general-game",
			"deck:general-language",
			"deck:general-client",
			"deck:general-update",
			"deck:general-recording",
			"deck:tclient-info-files",
		};

		bool ContainsStableId(const std::vector<const char *> &vStableIds, const char *pStableId)
		{
			if(pStableId == nullptr)
				return false;
			return std::any_of(vStableIds.begin(), vStableIds.end(), [pStableId](const char *pCandidate) { return str_comp(pCandidate, pStableId) == 0; });
		}

		uint64_t FoldRevision(uint64_t Hash, const uint64_t Revision)
		{
			return Hash * 1099511628211ULL ^ Revision;
		}
	} // namespace

	const std::vector<const char *> &VisualCardStableIds()
	{
		return s_vVisualCards;
	}

	const std::vector<const char *> &FunctionCardStableIds()
	{
		return s_vFunctionCards;
	}

	const std::vector<const char *> &HudCardStableIds()
	{
		return s_vHudCards;
	}

	const std::vector<const char *> &BindCardStableIds()
	{
		return s_vBindCards;
	}

	const std::vector<const char *> &NameplateCardStableIds()
	{
		return s_vNameplateCards;
	}

	uint64_t NameplateMeasureContentRevision()
	{
		return (static_cast<uint64_t>(g_Config.m_ClNamePlatesClan != 0) << 0) |
		       (static_cast<uint64_t>(g_Config.m_ClNamePlatesIds != 0) << 1) |
		       (static_cast<uint64_t>(g_Config.m_ClNamePlatesIdsSeparateLine != 0) << 2) |
		       (static_cast<uint64_t>(g_Config.m_ClNamePlatesStrong != 0) << 3) |
		       (static_cast<uint64_t>(g_Config.m_ClShowDirection > 0) << 4) |
		       (static_cast<uint64_t>(g_Config.m_QmNameplateEffectAutoLod != 0) << 5) |
		       (static_cast<uint64_t>(g_Config.m_QmNameplateTextEffectsEnabled != 0) << 6);
	}

	const std::vector<const char *> &TeeCardStableIds()
	{
		return s_vTeeCards;
	}

	bool HasCardModule(const char *pStableId)
	{
		return IsTClientCard(pStableId) || IsStandardCard(pStableId) || (pStableId != nullptr && (str_comp(pStableId, "qm:chat_bubble") == 0 || str_comp(pStableId, "qm:entity_overlay") == 0 || str_comp(pStableId, "qm:bind_status_hud") == 0)) || ContainsStableId(s_vVisualCards, pStableId) || ContainsStableId(s_vFunctionCards, pStableId) || ContainsStableId(s_vHudCards, pStableId) || ContainsStableId(s_vBindCards, pStableId) || ContainsStableId(s_vNameplateCards, pStableId) || ContainsStableId(s_vTeeCards, pStableId) || ContainsStableId(s_vTitleCards, pStableId) || ContainsStableId(s_vGeneralCards, pStableId) || ContainsStableId(s_vControlsCards, pStableId);
	}

	const std::vector<const char *> &ControlsCardStableIds()
	{
		return s_vControlsCards;
	}

	const std::vector<const char *> &GeneralCardStableIds()
	{
		return s_vGeneralCards;
	}

	uint64_t GeneralMeasureContentRevision()
	{
		return (static_cast<uint64_t>(g_Config.m_ClAutoDemoRecord != 0) << 0) |
		       (static_cast<uint64_t>(g_Config.m_ClAutoScreenshot != 0) << 1) |
		       (static_cast<uint64_t>(g_Config.m_ClAutoStatboardScreenshot != 0) << 2) |
		       (static_cast<uint64_t>(g_Config.m_ClAutoCSV != 0) << 3) |
		       (static_cast<uint64_t>(g_Config.m_ClDyncam != 0 || g_Config.m_ClMouseFollowfactor > 0) << 4);
	}

	const std::vector<const char *> &TitleCardStableIds()
	{
		return s_vTitleCards;
	}

	uint64_t MeasureContentRevision(size_t LanguageCount, size_t ThemeCount)
	{
		uint64_t Revision = FoldRevision(0, (uint64_t)s_vVisualCards.size());
		Revision = FoldRevision(Revision, (uint64_t)s_vFunctionCards.size());
		Revision = FoldRevision(Revision, (uint64_t)s_vHudCards.size());
		Revision = FoldRevision(Revision, (uint64_t)s_vBindCards.size());
		Revision = FoldRevision(Revision, (uint64_t)s_vNameplateCards.size());
		Revision = FoldRevision(Revision, (uint64_t)s_vTeeCards.size());
		Revision = FoldRevision(Revision, (uint64_t)s_vTitleCards.size());
		Revision = FoldRevision(Revision, NameplateMeasureContentRevision());
		Revision = FoldRevision(Revision, static_cast<uint64_t>(s_vGeneralCards.size()));
		Revision = FoldRevision(Revision, GeneralMeasureContentRevision());
		Revision = FoldRevision(Revision, static_cast<uint64_t>(LanguageCount));
		Revision = FoldRevision(Revision, static_cast<uint64_t>(ThemeCount));
		return Revision;
	}
} // namespace qm_card_catalog

namespace qm_card_catalog
{
	namespace
	{
		constexpr const char *s_apStandardTabs[] = {
			"player", "graphics", "sound", "ddnet", "appearance-hud", "appearance-chat",
			"appearance-name-plate", "appearance-hook-collision", "appearance-entity", "appearance-laser", "tee7",
			// DDNet 页的「网络补偿」子页签：卡片仍是 DDNet 卡（deck:），只是归属子页不同。
			"ddnet-prediction",
			// 图像页「视觉效果」子页签：卡片效果 / 界面主题，实现仍在图像卡片构建器里。
			"graphics-visual"};

	}

	int StandardCardFamily(const char *pStableId)
	{
		if(pStableId == nullptr || str_startswith(pStableId, "deck:") == nullptr)
			return -1;
		const auto *pDefault = qm_card_registry::FindByStableId(pStableId);
		if(pDefault == nullptr || pDefault->m_pDefaultTab == nullptr)
			return -1;
		for(size_t Index = 0; Index < std::size(s_apStandardTabs); ++Index)
			if(str_comp(pDefault->m_pDefaultTab, s_apStandardTabs[Index]) == 0)
				return (int)Index;
		return -1;
	}

	bool IsStandardCard(const char *pStableId)
	{
		return StandardCardFamily(pStableId) >= 0;
	}
	ETClientCardFamily TClientCardFamily(const char *pStableId)
	{
		if(pStableId == nullptr || str_startswith(pStableId, "qm:") != nullptr || IsStandardCard(pStableId))
			return ETClientCardFamily::NONE;
		const auto *pDefault = qm_card_registry::FindByStableId(pStableId);
		if(pDefault == nullptr || pDefault->m_pDefaultTab == nullptr || pDefault->m_pNavigationStableId != nullptr)
			return ETClientCardFamily::NONE;
		const char *pTab = pDefault->m_pDefaultTab;
		if(str_comp(pStableId, "tclient:visual-nameplates") == 0 ||
			str_comp(pStableId, "tclient:rainbow") == 0 ||
			str_comp(pStableId, "tclient:tee-trails") == 0 ||
			str_comp(pStableId, "tclient:cursor") == 0)
			return ETClientCardFamily::MAIN;
		if(str_comp(pTab, "tclient-bind-wheel") == 0)
			return ETClientCardFamily::BIND_WHEEL;
		if(str_comp(pTab, "tclient-chat-binds") == 0)
			return ETClientCardFamily::CHAT_BINDS;
		if(str_comp(pTab, "tclient-warlist") == 0)
			return ETClientCardFamily::WARLIST;
		if(str_comp(pTab, "tclient-status-bar") == 0)
			return ETClientCardFamily::STATUS_BAR;
		if(str_comp(pTab, "tclient-profiles") == 0)
			return ETClientCardFamily::PROFILES;
		if(str_comp(pTab, "tclient-configs") == 0)
			return ETClientCardFamily::CONFIGS;
		if(str_comp(pTab, "tclient") == 0 || str_comp(pTab, "ddnet-prediction") == 0 || str_comp(pTab, "appearance-entity") == 0)
			return ETClientCardFamily::MAIN;
		return ETClientCardFamily::NONE;
	}

	bool IsTClientCard(const char *pStableId)
	{
		return TClientCardFamily(pStableId) != ETClientCardFamily::NONE;
	}

	const std::vector<const char *> &CatalogPageStableIds(const char *pTab)
	{
		static const auto s_Cards = [] {
			std::map<std::string, std::vector<const char *>> Cards;
			for(const auto &Default : qm_card_registry::Defaults())
			{
				if(!IsStandardCard(Default.m_pStableId) && !IsTClientCard(Default.m_pStableId) && str_comp(Default.m_pStableId, "qm:chat_bubble") != 0 && str_comp(Default.m_pStableId, "qm:entity_overlay") != 0 && str_comp(Default.m_pStableId, "qm:bind_status_hud") != 0)
					continue;
				Cards[Default.m_pDefaultTab].push_back(Default.m_pStableId);
			}
			return Cards;
		}();
		static const std::vector<const char *> s_Empty;
		const auto It = s_Cards.find(pTab != nullptr ? pTab : "");
		return It != s_Cards.end() ? It->second : s_Empty;
	}
}
