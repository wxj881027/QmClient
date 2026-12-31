// 卡片目录 stableId 清单与查询：纯数据，不依赖 UI/菜单，
// 便于 testrunner 等目标在不链接 game-client 的情况下校验 HasCardModule。
#include <base/system.h>

#include <engine/shared/config.h>

#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>

#include <algorithm>
#include <map>
#include <string_view>
#include <vector>

namespace qm_card_catalog
{
	namespace
	{
		// 这些清单用于选择卡片构建器。页面归属由注册表提供。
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
			"qm:axiom_gores",
			"qm:emoticons",
			"qm:better_scoreboard",
			"qm:mini_features",
			"qm:self_kill_protection",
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
		};

		const std::vector<const char *> s_vHudCards = {
			"qm:dummy_miniview",
			"qm:coords",
			"qm:player_stats",
			"qm:input_overlay",
			"qm:hud_notifications",
			"qm:voice",
			"qm:dynamic_island",
			"qm:timers",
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
		};

		const std::vector<const char *> s_vTeeCards = {
			"deck:tee-identity",
			"deck:tee-skin-list",
			"deck:tee-skin-options",
			"deck:tee-skin-queue",
			"qm:skin_appearance",
			"qm:skin_transition",
			"deck:tee-glow",
			"deck:tee-glint",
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
			"deck:controls-chat",
			"deck:controls-dummy",
			"deck:controls-miscellaneous",
			"deck:controls-fast-practice",
			"deck:controls-bind-menu",
			"deck:controls-qm-modes",
			"deck:controls-custom",
#if defined(CONF_PLATFORM_ANDROID) || defined(CONF_PLATFORM_IOS) || defined(CONF_PLATFORM_HARMONYOS)
			"qm:mobile_spectator_mode",
#endif
		};

		const std::vector<const char *> s_vGeneralCards = {
			"deck:general-game",
			"deck:general-language",
			"deck:general-client",
			"deck:general-update",
			"deck:general-recording",
			"deck:tclient-info-files",
		};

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
		return CardSource(pStableId).m_Builder != ECardBuilder::NONE;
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
		static_assert(std::size(s_apStandardTabs) == STANDARD_FAMILY_COUNT);
		int ResolveStandardFamily(const char *pStableId, const char *pTab)
		{
			if(!str_startswith(pStableId, "deck:"))
				return -1;
			for(size_t Index = 0; Index < std::size(s_apStandardTabs); ++Index)
				if(str_comp(pTab, s_apStandardTabs[Index]) == 0)
					return (int)Index;
			return -1;
		}

		ETClientCardFamily ResolveTClientFamily(const char *pStableId, const char *pTab)
		{
			if(str_startswith(pStableId, "qm:"))
				return ETClientCardFamily::NONE;
			if(str_comp(pTab, "tclient-bind-wheel") == 0)
				return ETClientCardFamily::BIND_WHEEL;
			if(str_comp(pTab, "tclient-warlist") == 0)
				return ETClientCardFamily::WARLIST;
			if(str_comp(pTab, "tclient-status-bar") == 0)
				return ETClientCardFamily::STATUS_BAR;
			if(str_comp(pTab, "tclient-profiles") == 0)
				return ETClientCardFamily::PROFILES;
			if(str_comp(pTab, "controls-configs") == 0)
				return ETClientCardFamily::CONFIGS;
			if(str_startswith(pStableId, "tclient:") != nullptr)
				return ETClientCardFamily::MAIN;
			return ETClientCardFamily::NONE;
		}

		// 默认表只构建一次。先按页签确定通用构建器，再登记专有卡片，之后不再逐类查找。
		std::vector<SCardSource> BuildSources()
		{
			const auto &vDefaults = qm_card_registry::Defaults();
			std::vector<SCardSource> vSources(vDefaults.size());
			for(size_t Index = 0; Index < vDefaults.size(); ++Index)
			{
				const auto &Entry = vDefaults[Index];
				if(!Entry.m_pDefaultTab || Entry.m_pNavigationStableId || !Entry.m_pStableId)
					continue;
				auto &Source = vSources[Index];
				Source.m_StandardFamily = ResolveStandardFamily(Entry.m_pStableId, Entry.m_pDefaultTab);
				if(Source.m_StandardFamily >= 0)
					Source.m_Builder = ECardBuilder::STANDARD;
				else
				{
					Source.m_TClientFamily = ResolveTClientFamily(Entry.m_pStableId, Entry.m_pDefaultTab);
					if(Source.m_TClientFamily != ETClientCardFamily::NONE)
						Source.m_Builder = ECardBuilder::TCLIENT;
				}
			}
			const auto Assign = [&](const char *pId, ECardBuilder Builder) {
				if(const auto *pEntry = qm_card_registry::FindByStableId(pId))
				{
					auto &Source = vSources[pEntry - vDefaults.data()];
					if(Source.m_TClientFamily == ETClientCardFamily::NONE)
						Source.m_Builder = Builder;
				}
			};
			const auto AssignList = [&](const auto &vIds, ECardBuilder Builder) {
				for(const char *pId : vIds)
					Assign(pId, Builder);
			};
			AssignList(s_vHudCards, ECardBuilder::HUD);
			AssignList(s_vFunctionCards, ECardBuilder::FUNCTION);
			AssignList(s_vVisualCards, ECardBuilder::VISUAL);
			Assign("qm:chat_bubble", ECardBuilder::VISUAL);
			Assign("qm:entity_overlay", ECardBuilder::VISUAL);
			Assign("qm:voice", ECardBuilder::FUNCTION);
			AssignList(s_vTeeCards, ECardBuilder::TEE);
			AssignList(s_vNameplateCards, ECardBuilder::NAMEPLATE);
			AssignList(s_vTitleCards, ECardBuilder::TITLE);
			Assign("qm:self_kill_protection", ECardBuilder::SELF_KILL);
			Assign("qm:bind_editor", ECardBuilder::BIND_EDITOR);
			Assign("qm:bind_overview", ECardBuilder::BIND_OVERVIEW);
			AssignList(s_vGeneralCards, ECardBuilder::GENERAL);
			AssignList(s_vControlsCards, ECardBuilder::CONTROLS);
			return vSources;
		}
	}

	SCardSource CardSource(const char *pStableId)
	{
		const auto *pEntry = qm_card_registry::FindByStableId(pStableId);
		if(!pEntry)
			return {};
		static const auto s_vSources = BuildSources();
		return s_vSources[pEntry - qm_card_registry::Defaults().data()];
	}

	int StandardCardFamily(const char *pStableId)
	{
		return CardSource(pStableId).m_StandardFamily;
	}

	bool IsStandardCard(const char *pStableId)
	{
		return StandardCardFamily(pStableId) >= 0;
	}

	ETClientCardFamily TClientCardFamily(const char *pStableId)
	{
		return CardSource(pStableId).m_TClientFamily;
	}

	bool IsTClientCard(const char *pStableId)
	{
		return TClientCardFamily(pStableId) != ETClientCardFamily::NONE;
	}

	const std::vector<const char *> &CatalogPageStableIds(const char *pTab)
	{
		static const auto s_Cards = [] {
			std::map<std::string_view, std::vector<const char *>> Cards;
			for(const auto &Default : qm_card_registry::Defaults())
			{
				if(Default.m_pDefaultTab == nullptr || Default.m_pNavigationTab != nullptr || Default.m_pNavigationStableId != nullptr || !HasCardModule(Default.m_pStableId))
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
