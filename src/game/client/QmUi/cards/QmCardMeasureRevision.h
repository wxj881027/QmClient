#ifndef GAME_CLIENT_QMUI_CARDS_QMCARDMEASUREREVISION_H
#define GAME_CLIENT_QMUI_CARDS_QMCARDMEASUREREVISION_H

#include "QmCardCatalog.h"

#include <engine/shared/config.h>

#include <game/client/components/qmclient/console_appearance.h>

#include <algorithm>

namespace qm_card_catalog
{
	// 分类页、搜索页和卡片定义共用一份高度依赖，避免页面缓存挡住目录中的重测版本。
	inline uint64_t MeasureModuleCardRevision(const qm_module::EQmModuleId Id, const SQmFunctionCardLayoutState &Layout = {})
	{
		using qm_module::EQmModuleId;
		const bool DummyMiniViewExpanded = g_Config.m_QmDummyMiniView != 0;
		const bool DynamicIslandEnabled = g_Config.m_QmHudIslandEnabled != 0;
		switch(Id)
		{
		case EQmModuleId::GoresActor:
			return (g_Config.m_QmFreezeChatEnabled && g_Config.m_QmFreezeChatEmoticon ? 1u : 0u) |
			       (g_Config.m_QmGoresRescueEnabled ? 2u : 0u);
		case EQmModuleId::Gores:
			return (g_Config.m_QmGores ? 1u : 0u) | (Layout.m_FngServer ? 2u : 0u);
		case EQmModuleId::AxiomGores:
			return g_Config.m_QmAxiomAutoLogin ? 1u : 0u;
		case EQmModuleId::Emoticons:
			return (g_Config.m_QmShowOtherSuperEmotes ? 1u : 0u) |
			       (g_Config.m_QmShowOtherLaunchEmotes ? 2u : 0u);
		case EQmModuleId::WeaponTrajectory:
			return Layout.m_FngServer ? 2u : (g_Config.m_QmWeaponTrajectory != 0 ? 1u : 0u);
		case EQmModuleId::FriendNotify:
			return (g_Config.m_QmFriendOnlineAutoRefresh ? 1u : 0u) |
			       (g_Config.m_QmFriendEnterBroadcast ? 2u : 0u) |
			       (g_Config.m_QmFriendEnterAutoGreet ? 4u : 0u) |
			       (g_Config.m_QmFriendAutoFollow ? 8u : 0u);
		case EQmModuleId::BlockWords: return Layout.m_BlockWordsRevision * 2u + (g_Config.m_QmBlockWordsAction == 0 ? 0u : 1u);
		case EQmModuleId::Translate:
		{
			uint64_t Revision = 0;
			if(str_comp_nocase(g_Config.m_QmTranslateBackend, "ftapi") == 0)
				Revision = 1u;
			else if(str_comp_nocase(g_Config.m_QmTranslateBackend, "tencentcloud") == 0)
				Revision = 2u;
			else if(str_comp_nocase(g_Config.m_QmTranslateBackend, "libretranslate") == 0)
				Revision = 3u;
			else if(str_comp_nocase(g_Config.m_QmTranslateBackend, "llm") == 0)
				Revision = 4u;
			// mymemory 与 deepl 各有专属说明行/密钥行，切换后端即改变内容高度；
			// 版本必须两两不同，否则 Deck 的测量缓存不失效，卡片高度不随服务切换更新。
			else if(str_comp_nocase(g_Config.m_QmTranslateBackend, "mymemory") == 0)
				Revision = 5u;
			else if(str_comp_nocase(g_Config.m_QmTranslateBackend, "deepl") == 0)
				Revision = 6u;
			else if(str_comp_nocase(g_Config.m_QmTranslateBackend, "baidu") == 0)
				Revision = 7u;
			// 高级选项会增删多行控件，provider 还会影响端点和提示文案的可见性。
			Revision |= static_cast<uint64_t>(g_Config.m_QmTranslateShowAdvanced != 0) << 8;
			Revision |= static_cast<uint64_t>(std::clamp(g_Config.m_QmTranslateLlmProvider, 0, 15)) << 9;
			Revision |= static_cast<uint64_t>(g_Config.m_QmTranslateLlmEnableThinking != 0) << 13;
			return Revision;
		}
		case EQmModuleId::QiaFen:
			return (g_Config.m_QmQiaFenEnabled ? 4u : 0u) | (g_Config.m_QmAutoReplyMuted ? 1u : 0u) | (g_Config.m_QmAutoReplyMinimized ? 2u : 0u);
		case EQmModuleId::PieMenu: return (g_Config.m_QmPieMenuEnabled ? 1u : 0u) | (Layout.m_CrossServerFollowActive ? 2u : 0u);
		case EQmModuleId::MapUpload: return 1u;
		case EQmModuleId::HJAssist: return (g_Config.m_QmAutoTeamLock ? 1u : 0u) | (g_Config.m_QmPausedSpectatorFade ? 2u : 0u) | (g_Config.m_QmDummyDistanceLink ? 4u : 0u);
		case EQmModuleId::ChatBubble: return (g_Config.m_QmChatBubble ? 1u : 0u) | (g_Config.m_QmChatBubbleCustomColors ? 2u : 0u);
		case EQmModuleId::CameraView:
			return (g_Config.m_QmCameraDrift ? 1u : 0u) |
			       (Layout.m_FngServer ? 8u : (g_Config.m_QmDynamicFov ? 2u : 0u)) |
			       (g_Config.m_QmAspectPreset == 6 ? 4u : 0u);
		case EQmModuleId::SpectatorMode: return g_Config.m_QmCinematicCamera ? 1u : 0u;
		case EQmModuleId::WeaponAnimation:
			return (g_Config.m_QmWeaponSwitchAnim ? 1u : 0u) |
			       (g_Config.m_QmWeaponReloadAnim ? 2u : 0u);
		case EQmModuleId::CollisionHitbox:
			return (g_Config.m_QmHitboxMode || g_Config.m_QmShowCollisionHitbox ? 1u : 0u) | (Layout.m_FngServer ? 2u : 0u);
		case EQmModuleId::DummyMiniView: return DummyMiniViewExpanded ? 1u : 0u;
		case EQmModuleId::Coords: return g_Config.m_QmSpeedupReverseHint ? 1u : 0u;
		case EQmModuleId::Ime: return (g_Config.m_QmNewIme != 0 ? 1u : 0u) | (g_Config.m_QmImeAutoManage != 0 ? 2u : 0u);
		case EQmModuleId::PlayerStats: return (g_Config.m_QmPlayerStatsMapProgress ? 1u : 0u) | (static_cast<uint64_t>(g_Config.m_QmPlayerStatsMapProgressStyle) << 1);
		case EQmModuleId::InputOverlay: return g_Config.m_QmInputOverlay ? (g_Config.m_QmInputOverlayBongo ? 2u : 1u) : 0u;
		case EQmModuleId::Console: return static_cast<uint64_t>(g_Config.m_QmConsoleFontSize) | (static_cast<uint64_t>(QmConsoleAppearance::IsCustomScheme(g_Config.m_QmConsoleColorScheme)) << 8);
		case EQmModuleId::HudNotifications:
			return (g_Config.m_QmHudNotificationsEnabled ? 1u : 0u) | ((g_Config.m_QmHudNotificationsEnabled && g_Config.m_QmHudNotificationsSystem) ? 2u : 0u);
		case EQmModuleId::Voice: return ResolveQmHudVoiceRevision(g_Config.m_QmVoiceEnable != 0, g_Config.m_QmVoiceShowAdvanced != 0, g_Config.m_QmVoiceShowConnectionStatus != 0, g_Config.m_QmVoiceVadEnable != 0, g_Config.m_QmVoiceStereo != 0);
		case EQmModuleId::DynamicIsland:
		{
			uint64_t Revision = DynamicIslandEnabled ? 1u : 0u;
			if(DynamicIslandEnabled)
				Revision |= (g_Config.m_QmNotifyWhenLast ? 2u : 0u) | (g_Config.m_QmHudIslandQq ? 4u : 0u);
			if(g_Config.m_QmSmtcEnable)
				Revision |= 8u;
			if(DynamicIslandEnabled && g_Config.m_QmHudIslandGlow)
				Revision |= 32u;
			if(DynamicIslandEnabled && g_Config.m_QmSmtcEnable && g_Config.m_QmSmtcShowHud)
				Revision |= 16u;
			return Revision;
		}
		case EQmModuleId::Timers: return (g_Config.m_QmHookCountdown ? 1u : 0u) | (g_Config.m_QmSwitchCountdown ? 2u : 0u);
		case EQmModuleId::Lyrics:
			// 自动切换也会改变来源附加行及 LX Music 设置按钮的高度。
			return (Layout.m_LyricsSourceRevision << 1) | (g_Config.m_QmLyricsEnable ? 1u : 0u);
		case EQmModuleId::Background3D: return ResolveQmHudBackground3DRevision(g_Config.m_Qm3DParticles != 0, g_Config.m_Qm3DParticlesColorMode == 1, g_Config.m_Qm3DParticlesGlow != 0, g_Config.m_Qm3DParticlesTrail != 0, g_Config.m_Qm3DParticlesPulse != 0, g_Config.m_Qm3DParticlesTwinkle != 0);
		case EQmModuleId::GoresDrownBoard:
			return (g_Config.m_QmGoresDrownBoard != 0 ? 1u : 0u) |
			       (g_Config.m_QmGoresRelativeProgress != 0 ? 2u : 0u) |
			       (g_Config.m_QmGoresRelativeProgressMode == 1 ? 4u : 0u);
		case EQmModuleId::SkinAppearance:
			return (g_Config.m_QmColorFreeze ? 1u : 0u) |
			       (g_Config.m_QmWhiteFeet ? 2u : 0u) |
			       (g_Config.m_QmCycleTeeHue ? 4u : 0u) |
			       ((g_Config.m_QmSkinOutlineLocal || g_Config.m_QmSkinOutlineOthers) ? 8u : 0u) |
			       (g_Config.m_QmTinyTees ? 16u : 0u) |
			       (g_Config.m_QmJellyTee ? 32u : 0u) |
			       (g_Config.m_ClShowNinja ? 64u : 0u) |
			       (g_Config.m_ClShowFreezeBars ? 128u : 0u) |
			       (g_Config.m_ClFreezeStars ? 256u : 0u);
		case EQmModuleId::SkinTransition:
			return g_Config.m_QmSkinChangeTransition ? 1u : 0u;
		default: return 0u;
		}
	}

	inline uint64_t MeasureModuleCardsRevision(const SQmFunctionCardLayoutState &Layout = {})
	{
		uint64_t Revision = 0;
		for(int Index = 0; Index < static_cast<int>(qm_module::QmModuleCount); ++Index)
			Revision = Revision * 1099511628211ULL ^ MeasureModuleCardRevision(static_cast<qm_module::EQmModuleId>(Index), Layout);
		return Revision;
	}
} // namespace qm_card_catalog

#endif // GAME_CLIENT_QMUI_CARDS_QMCARDMEASUREREVISION_H
