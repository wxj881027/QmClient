/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

// Test PR: This is a simple comment to verify the PR workflow

#include "gameclient.h"

#include "QmUi/UiTextRenderState.h"
#include "components/assets_resource_registry.h"
#include "components/background.h"
#include "components/binds.h"
#include "components/broadcast.h"
#include "components/camera.h"
#include "components/chat.h"
#include "components/console.h"
#include "components/controls.h"
#include "components/countryflags.h"
#include "components/damageind.h"
#include "components/debughud.h"
#include "components/effects.h"
#include "components/emoticon.h"
#include "components/freezebars.h"
#include "components/ghost.h"
#include "components/hud.h"
#include "components/infomessages.h"
#include "components/items.h"
#include "components/mapimages.h"
#include "components/maplayers.h"
#include "components/mapsounds.h"
#include "components/menu_background.h"
#include "components/menus.h"
#include "components/motd.h"
#include "components/nameplates.h"
#include "components/particles.h"
#include "components/players.h"
#include "components/qmclient/camera_network.h"
#include "components/qmclient/collision_position.h"
#include "components/qmclient/dummy_input.h"
#include "components/qmclient/ime_gradient_probe.h"
#include "components/qmclient/item_render_math.h"
#include "components/qmclient/jelly_tee.h"
#include "components/qmclient/modes.h"
#include "components/qmclient/perf_logging.h"
#include "components/qmclient/player_display_privacy.h"
#include "components/qmclient/predicted_event_queue.h"
#include "components/qmclient/qm_hook_coll_tuning.h"
#include "components/qmclient/qmclient_utils.h"
#include "components/qmclient/race_timing.h"
#include "components/qmclient/screenshot_manager.h"
#include "components/qmclient/spectator_selection.h"
#include "components/qmclient/streamer_word_filter.h"
#include "components/qmclient/world_event_gate.h"
#include "components/race_demo.h"
#include "components/scoreboard.h"
#include "components/settings_resource_jobs.h"
#include "components/settings_runtime_cache.h"
#include "components/skins.h"
#include "components/skins7.h"
#include "components/sounds.h"
#include "components/spectator.h"
#include "components/statboard.h"
#include "components/tclient/fast_practice.h"
#include "components/voting.h"
#include "lineinput.h"
#include "map_settings.h"
#include "prediction/entities/character.h"
#include "prediction/entities/projectile.h"
#include "race.h"
#include "render.h"

#include <base/log.h>
#include <base/math.h>
#include <base/perf_timer.h>
#include <base/system.h>
#include <base/vmath.h>

#include <engine/client/checksum.h>
#include <engine/client/enums.h>
#include <engine/demo.h>
#include <engine/discord.h>
#include <engine/editor.h>
#include <engine/engine.h>
#include <engine/favorites.h>
#include <engine/friends.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/graphics.h>
#include <engine/map.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/config_tags.h>
#include <engine/shared/csv.h>
#include <engine/shared/protocol_ex.h>
#include <engine/shared/qm_background_refresh.h>
#include <engine/sound.h>
#include <engine/storage.h>
#include <engine/textrender.h>
#include <engine/updater.h>

#include <generated/client_data.h>
#include <generated/client_data7.h>

#include <chrono>
#include <cinttypes>
#include <cstdlib>
#include <ctime>
#include <thread>

namespace
{
	void NormalizeSixupSkinName(char *pSkinName, int SkinNameSize)
	{
		if(!CSkin::IsValidName(pSkinName))
		{
			str_copy(pSkinName, "default", SkinNameSize);
		}
	}

	void LogSettingsLoadingPrewarmEvent(const IClient *pClient, const char *pEvent, int CompletedSteps, int MaxAttempts, int TeeWarmupEntries, int ConsecutiveNoProgressSteps, uint64_t UploadsCompleted, uint64_t LoadsCompleted, int MissingTextPlanItems, int TextPoolEntries, int PlanCollected, float ElapsedMs)
	{
		if(!g_Config.m_QmPerfEnabled)
			return;
		char aPayload[384];
		str_format(aPayload, sizeof(aPayload), "event=%s steps=%d max_attempts=%d tee_entries=%d stall_steps=%d uploads_completed=%" PRIu64 " loads_completed=%" PRIu64 " missing_text_items=%d text_pool_entries=%d plan_collected=%d elapsed_ms=%.2f",
			pEvent != nullptr ? pEvent : "startup_prewarm",
			CompletedSteps,
			MaxAttempts,
			TeeWarmupEntries,
			ConsecutiveNoProgressSteps,
			UploadsCompleted,
			LoadsCompleted,
			MissingTextPlanItems,
			TextPoolEntries,
			PlanCollected,
			ElapsedMs);
		QmPerfLogPayload("perf/settings-warmup", aPayload, pClient, "settings:tee");
	}

	void LogQmIconDiagnostics(const IClient *pClient)
	{
		const uint64_t Draws = CQmIconDrawDiagnostics::Take();
		if(!QmPerfEnabled())
			return;
		static uint64_t s_Draws = 0;
		static int64_t s_LastLog = 0;
		s_Draws += Draws;
		if(time_get() - s_LastLog < time_freq())
			return;
		char aPayload[128];
		str_format(aPayload, sizeof(aPayload), "event=icon_summary ttf_draws=%" PRIu64, s_Draws);
		QmPerfLogPayloadForce("perf/icons", aPayload, pClient);
		s_Draws = 0;
		s_LastLog = time_get();
	}

} // namespace
#include <generated/protocol.h>
#include <generated/protocol7.h>
#include <generated/protocolglue.h>

#include <game/client/components/jump_hint_utils.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/sponsor_nudge.h>
#include <game/client/frame_scheduler.h>
#include <game/client/projectile_data.h>
#include <game/localization.h>
#include <game/mapitems.h>
#include <game/teamscore.h>
#include <game/version.h>

namespace
{
	constexpr int DEMO_INPUT_KEY_STATE_SIZE = KEY_LAST / 8;

	void LogPerfStage(const CGameClient *pGameClient, const char *pStage, const double DurationMs, const bool Force = false, const char *pExtra = nullptr)
	{
		QmPerfLogStage("perf/gameclient", pStage, DurationMs, Force, pGameClient != nullptr ? pGameClient->Client() : nullptr, nullptr, nullptr, pExtra);
	}

	void ConDiscardLegacyHudIslandEdgeMargin(IConsole::IResult *, void *)
	{
	}

	void ConDiscardLegacyHookCountdownFlowStyle(IConsole::IResult *, void *)
	{
	}

	int QmLocalReferenceClientId(const CGameClient *pGameClient)
	{
		const int LocalId = pGameClient->m_aLocalIds[g_Config.m_ClDummy];
		if(LocalId >= 0 && LocalId < MAX_CLIENTS)
			return LocalId;
		const int MainLocalId = pGameClient->m_aLocalIds[0];
		return MainLocalId >= 0 && MainLocalId < MAX_CLIENTS ? MainLocalId : -1;
	}

	bool QmCachedOtherTeam(const CGameClient *pGameClient, int ClientId)
	{
		if(ClientId < 0 || ClientId >= MAX_CLIENTS)
			return false;

		if(pGameClient->m_Snap.m_LocalClientId >= 0)
			return pGameClient->IsOtherTeam(ClientId);

		// ProcessEvents 先于角色快照解析。旁观目标从当前快照取，死亡角色的
		// Solo 状态用上次解析的值，因为当前快照可能已经没有这个角色。
		const int LocalId = QmLocalReferenceClientId(pGameClient);
		if(LocalId < 0)
			return false;
		int ReferenceId = LocalId;
		const auto *pSpec = static_cast<const CNetObj_SpectatorInfo *>(pGameClient->Client()->SnapFindItem(IClient::SNAP_CURRENT, NETOBJTYPE_SPECTATORINFO, LocalId));
		if(pSpec != nullptr)
			ReferenceId = pSpec->m_SpectatorId;
		else if(pGameClient->m_aClients[LocalId].m_Team == TEAM_SPECTATORS)
			return false;
		if(ReferenceId < 0 || ReferenceId >= MAX_CLIENTS)
			return false;

		const bool Local = ReferenceId == ClientId;
		if((pGameClient->m_aClients[ReferenceId].m_Solo || pGameClient->m_aClients[ClientId].m_Solo) && !Local)
			return true;

		if(pGameClient->m_Teams.Team(ClientId) == pGameClient->m_Teams.TeamSuper() || pGameClient->m_Teams.Team(ReferenceId) == pGameClient->m_Teams.TeamSuper())
			return false;

		return pGameClient->m_Teams.Team(ClientId) != pGameClient->m_Teams.Team(ReferenceId);
	}

	float QmKnownOwnerEventAlpha(CGameClient *pGameClient, int Owner)
	{
		if(g_Config.m_ClShowOthersAlpha == 100 || !QmCachedOtherTeam(pGameClient, Owner))
			return 1.0f;
		return g_Config.m_ClShowOthersAlpha / 100.0f;
	}

	void QmAddUniqueOwnerCandidate(int &Owner, bool &Ambiguous, int Candidate)
	{
		if(Candidate < 0 || Candidate >= MAX_CLIENTS || Ambiguous)
			return;

		if(Owner < 0)
			Owner = Candidate;
		else if(Owner != Candidate)
			Ambiguous = true;
	}

	float QmDistancePointSegment(vec2 Pos, vec2 From, vec2 To)
	{
		const vec2 Segment = To - From;
		const float SegmentLengthSquared = length_squared(Segment);
		if(SegmentLengthSquared <= 0.000001f)
			return distance(Pos, From);

		const float Progress = std::clamp(dot(Pos - From, Segment) / SegmentLengthSquared, 0.0f, 1.0f);
		return distance(Pos, From + Segment * Progress);
	}

	bool QmProjectileMotion(const CProjectileData &Projectile, const CTuningParams *pTuning, float &Curvature, float &Speed)
	{
		if(Projectile.m_Type == WEAPON_GRENADE)
		{
			Curvature = pTuning->m_GrenadeCurvature;
			Speed = pTuning->m_GrenadeSpeed;
			return true;
		}
		if(Projectile.m_Type == WEAPON_SHOTGUN)
		{
			Curvature = pTuning->m_ShotgunCurvature;
			Speed = pTuning->m_ShotgunSpeed;
			return true;
		}
		if(Projectile.m_Type == WEAPON_GUN)
		{
			Curvature = pTuning->m_GunCurvature;
			Speed = pTuning->m_GunSpeed;
			return true;
		}
		return false;
	}

	void QmAddExplosionProjectileCandidate(CGameClient *pGameClient, int &Owner, bool &Ambiguous, const CProjectileData &Projectile, vec2 Pos)
	{
		if(!Projectile.HasValidStart() || !Projectile.m_ExtraInfo || !Projectile.m_Explosive || Projectile.m_Owner < 0 || Projectile.m_Owner >= MAX_CLIENTS)
			return;

		float Curvature = 0.0f;
		float Speed = 0.0f;
		const int TuneZone = std::clamp(Projectile.m_TuneZone, 0, NUM_TUNEZONES - 1);
		if(!QmProjectileMotion(Projectile, pGameClient->GetTuning(TuneZone), Curvature, Speed))
			return;

		const float FromTime = std::max(0.0f, QmItemTickDelta(pGameClient->Client()->PrevGameTick(g_Config.m_ClDummy), Projectile.m_StartTick) / (float)pGameClient->Client()->GameTickSpeed());
		const float ToTime = std::max(0.0f, QmItemTickDelta(pGameClient->Client()->GameTick(g_Config.m_ClDummy), Projectile.m_StartTick) / (float)pGameClient->Client()->GameTickSpeed());
		if(ToTime <= 0.0f && Projectile.m_StartTick > pGameClient->Client()->GameTick(g_Config.m_ClDummy))
			return;

		vec2 From, To;
		if(!Projectile.TryCalcPositions(Curvature, Speed, FromTime, ToTime, From, To))
			return;
		constexpr float MaxExplosionOwnerDistance = 96.0f;
		if(QmDistancePointSegment(Pos, From, To) <= MaxExplosionOwnerDistance)
			QmAddUniqueOwnerCandidate(Owner, Ambiguous, Projectile.m_Owner);
	}

	void QmAddExplosionWorldCandidates(CGameClient *pGameClient, CGameWorld &World, int &Owner, bool &Ambiguous, vec2 Pos)
	{
		for(CProjectile *pProj = static_cast<CProjectile *>(World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE)); pProj; pProj = static_cast<CProjectile *>(pProj->TypeNext()))
		{
			const CProjectileData Projectile = pProj->GetData();
			QmAddExplosionProjectileCandidate(pGameClient, Owner, Ambiguous, Projectile, Pos);
		}
	}

	bool QmIsProjectileSnapType(int Type)
	{
		return Type == NETOBJTYPE_PROJECTILE || Type == NETOBJTYPE_DDRACEPROJECTILE || Type == NETOBJTYPE_DDNETPROJECTILE;
	}

	int QmInferExplosionOwner(CGameClient *pGameClient, vec2 Pos)
	{
		int Owner = -1;
		bool Ambiguous = false;

		for(const CSnapEntities &Ent : pGameClient->SnapEntities())
		{
			if(!QmIsProjectileSnapType(Ent.m_Item.m_Type))
				continue;
			const CProjectileData Projectile = ExtractProjectileInfo(Ent.m_Item.m_Type, Ent.m_Item.m_pData, &pGameClient->m_GameWorld, Ent.m_pDataEx);
			QmAddExplosionProjectileCandidate(pGameClient, Owner, Ambiguous, Projectile, Pos);
		}

		QmAddExplosionWorldCandidates(pGameClient, pGameClient->m_GameWorld, Owner, Ambiguous, Pos);
		QmAddExplosionWorldCandidates(pGameClient, pGameClient->m_PredictedWorld, Owner, Ambiguous, Pos);
		QmAddExplosionWorldCandidates(pGameClient, pGameClient->m_PrevPredictedWorld, Owner, Ambiguous, Pos);

		return Ambiguous ? -1 : Owner;
	}

	void QmAddHammerAttackSample(
		SQmHammerAttackSample *pSamples,
		int &NumSamples,
		int MaxSamples,
		int ClientId,
		const CNetObj_Character *pCurrent,
		const CNetObj_Character *pPrevious,
		bool HammerHitEnabled,
		int DDTeam,
		bool Solo,
		bool Super)
	{
		if(pCurrent == nullptr || NumSamples >= MaxSamples)
			return;
		SQmHammerAttackSample &Sample = pSamples[NumSamples++];
		Sample.m_ClientId = ClientId;
		Sample.m_AttackTick = pCurrent->m_AttackTick;
		Sample.m_Weapon = pCurrent->m_Weapon;
		Sample.m_PrevWeapon = pPrevious != nullptr ? pPrevious->m_Weapon : pCurrent->m_Weapon;
		Sample.m_HammerHitEnabled = HammerHitEnabled;
		Sample.m_PrevPos = pPrevious != nullptr ? vec2(pPrevious->m_X, pPrevious->m_Y) : vec2(pCurrent->m_X, pCurrent->m_Y);
		Sample.m_CurPos = vec2(pCurrent->m_X, pCurrent->m_Y);
		Sample.m_Direction = direction(pCurrent->m_Angle / 256.0f);
		Sample.m_ProximityRadius = CCharacterCore::PhysicalSize();
		Sample.m_DDTeam = DDTeam;
		Sample.m_Solo = Solo;
		Sample.m_Super = Super;
	}

	SQmHammerHitMatch QmInferHammerHit(CGameClient *pGameClient, vec2 Pos, int EventTick)
	{
		SQmHammerAttackSample aAttackSamples[MAX_CLIENTS];
		SQmHammerTargetSample aTargetSamples[MAX_CLIENTS];
		int NumAttackSamples = 0;
		int NumTargetSamples = 0;
		for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
		{
			const auto *pCurrent = static_cast<const CNetObj_Character *>(pGameClient->Client()->SnapFindItem(IClient::SNAP_CURRENT, NETOBJTYPE_CHARACTER, ClientId));
			const auto *pPrevious = static_cast<const CNetObj_Character *>(pGameClient->Client()->SnapFindItem(IClient::SNAP_PREV, NETOBJTYPE_CHARACTER, ClientId));
			const CGameClient::CSnapState::CCharacterInfo &Character = pGameClient->m_Snap.m_aCharacters[ClientId];
			const int CharacterFlags = Character.m_HasExtendedData ? Character.m_ExtendedData.m_Flags : 0;
			const bool HammerHitEnabled = (CharacterFlags & CHARACTERFLAG_HAMMER_HIT_DISABLED) == 0;
			const int DDTeam = pGameClient->m_Teams.Team(ClientId);
			const bool Solo = (CharacterFlags & CHARACTERFLAG_SOLO) != 0;
			const bool Super = (CharacterFlags & CHARACTERFLAG_SUPER) != 0 || QmIsHammerSuperTeam(DDTeam, pGameClient->m_Teams.m_NumDDRaceTeams);
			QmAddHammerAttackSample(aAttackSamples, NumAttackSamples, std::size(aAttackSamples), ClientId, pCurrent, pPrevious, HammerHitEnabled, DDTeam, Solo, Super);
			if((pCurrent == nullptr && pPrevious == nullptr) || NumTargetSamples >= MAX_CLIENTS)
				continue;
			SQmHammerTargetSample &Target = aTargetSamples[NumTargetSamples++];
			Target.m_ClientId = ClientId;
			Target.m_PrevPos = pPrevious != nullptr ? vec2(pPrevious->m_X, pPrevious->m_Y) : vec2(pCurrent->m_X, pCurrent->m_Y);
			Target.m_CurPos = pCurrent != nullptr ? vec2(pCurrent->m_X, pCurrent->m_Y) : Target.m_PrevPos;
			Target.m_ProximityRadius = CCharacterCore::PhysicalSize();
			Target.m_DDTeam = DDTeam;
			Target.m_Solo = Solo;
			Target.m_Super = Super;
		}

		return QmMatchHammerHitEvent(Pos, EventTick, aAttackSamples, NumAttackSamples, aTargetSamples, NumTargetSamples);
	}

	void SetDemoInputKeyState(unsigned char *pKeyStates, int Key, bool Pressed)
	{
		dbg_assert(Key >= KEY_FIRST && Key < KEY_LAST, "invalid demo input key");
		const unsigned char Mask = 1U << (Key & 7);
		if(Pressed)
			pKeyStates[Key >> 3] |= Mask;
		else
			pKeyStates[Key >> 3] &= ~Mask;
	}

	// 自定义单图资源（gui_cursor / arrow / strong_weak）以整张纹理 + sprite 子区域绘制，
	// 没法像 sprite 纹理那样逐个回退。这里按 qm_blank_asset_fallback 的语义，先把自定义图里
	// 全透明的 sprite 区域用内置默认图补齐，再整张上传，效果与 LoadSpriteTexture 一致。
	// 两张图的像素尺寸允许不同：sprite 位置按各自画布的格比例换算（格数量相同），
	// 因此换成别的分辨率的材质仍然能取到对应格，而不是要求像素尺寸一致。
	void FillBlankNamedAssetSprites(CGameClient *pGameClient, int ImageId, CImageInfo &ImgInfo)
	{
		if(g_Config.m_QmBlankAssetFallback == 0)
			return;
		const char *pDefaultPath = g_pData->m_aImages[ImageId].m_pFilename;
		if(pDefaultPath[0] == '\0')
			return;

		CImageInfo DefaultImgInfo;
		if(!pGameClient->Graphics()->LoadPng(DefaultImgInfo, pDefaultPath, IStorage::TYPE_ALL))
			return;
		// 回退图必须是同一图集的默认文件：格坐标按各自网格换算，换别的图集（列数不同）会取到错误区域。
		// 格式必须一致（含 alpha），否则连空白判定都不成立。
		if(DefaultImgInfo.m_Format != ImgInfo.m_Format)
		{
			DefaultImgInfo.Free();
			return;
		}

		bool AnySprite = false;
		for(int SpriteId = 0; SpriteId < NUM_SPRITES; ++SpriteId)
		{
			const CDataSprite &Sprite = g_pData->m_aSprites[SpriteId];
			if(Sprite.m_pSet == nullptr || Sprite.m_pSet->m_pImage != &g_pData->m_aImages[ImageId])
				continue;
			AnySprite = true;

			const int GridX = Sprite.m_pSet->m_Gridx;
			const int GridY = Sprite.m_pSet->m_Gridy;
			size_t x = 0, y = 0, w = 0, h = 0;
			size_t FallbackX = 0, FallbackY = 0, FallbackW = 0, FallbackH = 0;
			if(!ResolveSpritePixelRect(ImgInfo.m_Width, ImgInfo.m_Height, GridX, GridY, Sprite.m_X, Sprite.m_Y, Sprite.m_W, Sprite.m_H, x, y, w, h))
				continue;
			if(!ResolveSpritePixelRect(DefaultImgInfo.m_Width, DefaultImgInfo.m_Height, GridX, GridY, Sprite.m_X, Sprite.m_Y, Sprite.m_W, Sprite.m_H, FallbackX, FallbackY, FallbackW, FallbackH))
				continue;
			if(CopyFallbackOverBlankRect(ImgInfo, DefaultImgInfo, x, y, w, h, FallbackX, FallbackY, FallbackW, FallbackH))
				log_warn("graphics", "Asset sprite '%s' is empty, falling back to the default sprite", Sprite.m_pName);
		}
		if(!AnySprite && CopyFallbackOverBlankRect(ImgInfo, DefaultImgInfo, 0, 0, ImgInfo.m_Width, ImgInfo.m_Height, 0, 0, DefaultImgInfo.m_Width, DefaultImgInfo.m_Height))
		{
			// 没有任何 sprite 引用该图（例如光标），整张空白时按整图回退；分辨率不同则按比例缩放。
			log_warn("graphics", "Asset '%s' is empty, falling back to the default asset", pDefaultPath);
		}
		DefaultImgInfo.Free();
	}

	void LoadNamedSingleFileImage(CGameClient *pGameClient, int ImageId, const char *pCategoryId, const char *pActiveName)
	{
		if(ImageId < 0 || ImageId >= g_pData->m_NumImages || pCategoryId == nullptr || pActiveName == nullptr)
			return;

		if(IsBlankAssetName(pActiveName))
		{
			// 客户端自带空白材质：按内置默认图的尺寸与格式造一张全透明图。
			// 开关关闭（默认）时显式留空优先；开关打开则按官方行为直接采用内置默认图。
			CImageInfo BlankImgInfo;
			if(pGameClient->Graphics()->LoadPng(BlankImgInfo, g_pData->m_aImages[ImageId].m_pFilename, IStorage::TYPE_ALL))
			{
				if(g_Config.m_QmBlankAssetFallback == 0)
					ClearImageToTransparent(BlankImgInfo);
				IGraphics::CTextureHandle BlankTexture = pGameClient->Graphics()->LoadTextureRawMove(BlankImgInfo, 0, QM_BLANK_ASSET_NAME);
				if(BlankTexture.IsValid() && !BlankTexture.IsNullTexture())
				{
					pGameClient->Graphics()->UnloadTexture(&g_pData->m_aImages[ImageId].m_Id);
					g_pData->m_aImages[ImageId].m_Id = BlankTexture;
				}
			}
			return;
		}

		IGraphics::CTextureHandle NewTexture;

		for(const std::string &Candidate : BuildNamedSingleFileAssetCandidates(pCategoryId, pActiveName))
		{
			if(Candidate.empty())
				continue;

			// 只有开关打开且文件可按 PNG 解码时才需要像素级判定；其余情况（开关关闭、
			// WebP 等非 PNG 文件）都走原来的整文件加载路径，行为与以前完全一致。
			CImageInfo ImgInfo;
			if(g_Config.m_QmBlankAssetFallback != 0 && pGameClient->Graphics()->LoadPng(ImgInfo, Candidate.c_str(), IStorage::TYPE_ALL))
			{
				FillBlankNamedAssetSprites(pGameClient, ImageId, ImgInfo);
				NewTexture = pGameClient->Graphics()->LoadTextureRawMove(ImgInfo, 0, Candidate.c_str());
			}
			else
			{
				NewTexture = pGameClient->Graphics()->LoadTexture(Candidate.c_str(), IStorage::TYPE_ALL);
			}
			if(NewTexture.IsValid() && !NewTexture.IsNullTexture())
				break;
			NewTexture = IGraphics::CTextureHandle();
		}

		if(!NewTexture.IsValid() || NewTexture.IsNullTexture())
			return;

		pGameClient->Graphics()->UnloadTexture(&g_pData->m_aImages[ImageId].m_Id);
		g_pData->m_aImages[ImageId].m_Id = NewTexture;
	}
}

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <utility>

using namespace std::chrono_literals;

constexpr int QM_SKIN_CHANGE_TRANSITION_SCOPE_OWN = 0;
constexpr int QM_SKIN_CHANGE_TRANSITION_SCOPE_LOCAL = 1;
constexpr int QM_SKIN_CHANGE_TRANSITION_SCOPE_ALL = 2;

namespace
{
	float EffectiveFastInputOffsetTicks(const CGameClient *pGameClient)
	{
		SQmFastInputSettings Settings;
		Settings.m_Enabled = pGameClient->TClientComponent().IsFastInputActive();
		Settings.m_FastAmountMs = g_Config.m_QmFastInputAmount;
		return QmEffectiveFastInputOffsetTicks(Settings);
	}

	int FastInputPredictionTicks(float OffsetTicks)
	{
		return QmFastInputPredictionTicks(OffsetTicks);
	}

	bool EffectiveFastInputOthers(const CGameClient *pGameClient)
	{
		return QmEffectiveFastInputOthers(pGameClient->TClientComponent().IsFastInputActive(), g_Config.m_QmFastInputOthers != 0);
	}

} // namespace

const char *CGameClient::Version() const { return GAME_VERSION; }
const char *CGameClient::NetVersion() const { return GAME_NETVERSION; }
const char *CGameClient::NetVersion7() const { return GAME_NETVERSION7; }
int CGameClient::DDNetVersion() const { return DDNET_VERSION_NUMBER; }
const char *CGameClient::DDNetVersionStr() const { return m_aDDNetVersionStr; }
int CGameClient::ClientVersion7() const { return CLIENT_VERSION7; }
const char *CGameClient::GetItemName(int Type) const { return m_NetObjHandler.GetObjName(Type); }

qmclient::replay::SReplaySessionStatus CGameClient::ReplaySessionStatus() const
{
	qmclient::replay::SReplaySessionInputs Inputs;
	Inputs.m_ViewModeActive = m_RankGhost.IsViewModeActive();
	Inputs.m_ManualActive = m_Ghost.ManualModeActive();
	Inputs.m_ManualPlaying = m_Ghost.ManualPlaying();
	Inputs.m_ManualTick = m_Ghost.ManualPlaybackTick();
	Inputs.m_ManualEndTick = m_Ghost.ManualEndTick();
	Inputs.m_ManualSpeed = m_Ghost.ManualSpeed();
	return qmclient::replay::QmResolveReplaySessionStatus(Inputs);
}

bool CGameClient::CanRunRuntimeConfigConchainEffects() const
{
	return m_pClient != nullptr && m_pClient->GlobalTime();
}

bool CGameClient::ClientStateOnline() const
{
	return m_pClient != nullptr && m_pClient->State() == IClient::STATE_ONLINE;
}

bool CGameClient::ClientStateAtLeastOnline() const
{
	return m_pClient != nullptr && m_pClient->State() >= IClient::STATE_ONLINE;
}

void CGameClient::StopRaceRecordIfRecording() const
{
	if(m_pClient != nullptr && m_pClient->RaceRecord_IsRecording())
		m_pClient->RaceRecord_Stop();
}

IFrameScheduler *CGameClient::FrameScheduler() const
{
	return m_pFrameScheduler;
}

void CGameClient::OnConsoleInit()
{
	m_pEngine = Kernel()->RequestInterface<IEngine>();
	m_pClient = Kernel()->RequestInterface<IClient>();
	m_pTextRender = Kernel()->RequestInterface<ITextRender>();
	m_pSound = Kernel()->RequestInterface<ISound>();
	m_pConfigManager = Kernel()->RequestInterface<IConfigManager>();
	m_pConfig = m_pConfigManager->Values();
	m_pInput = Kernel()->RequestInterface<IInput>();
	m_pConsole = Kernel()->RequestInterface<IConsole>();
	m_pConsole->Register("qm_perf", "?i[0|1]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pUserData) {
		IConsole *pConsole = static_cast<IConsole *>(pUserData);
		if(pResult->NumArguments() == 0)
		{
			// 不带参数就是查询：打印当前开关，而不是甩一条 Usage。
			char aLine[96];
			str_format(aLine, sizeof(aLine), "qm_perf %d", static_cast<int>(QmPerfEnabled()));
			pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "qm_perf", aLine);
			return;
		}
		const int Enabled = pResult->GetInteger(0);
		if(!QmApplyPerfPreferences(Enabled, CConfig::ms_QmPerfDebugThresholdMs))
		{
			pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "qm_perf", Localize("Use qm_perf <0|1>"));
			return;
		}
		// 开关写进配置，下一次启动自动开始记录，不用每次手动开。
		g_Config.m_QmPerfAutoRecord = Enabled; }, m_pConsole, "Use qm_perf <0|1>");
	m_pStorage = Kernel()->RequestInterface<IStorage>();
	m_pDemoPlayer = Kernel()->RequestInterface<IDemoPlayer>();
	m_pServerBrowser = Kernel()->RequestInterface<IServerBrowser>();
	m_pEditor = Kernel()->RequestInterface<IEditor>();
	m_pFavorites = Kernel()->RequestInterface<IFavorites>();
	m_pFriends = Kernel()->RequestInterface<IFriends>();
	m_pFoes = m_pClient->Foes();
	m_pDiscord = Kernel()->RequestInterface<IDiscord>();
	m_pFrameScheduler = Kernel()->RequestInterface<IFrameScheduler>();
#if defined(CONF_AUTOUPDATE)
	m_pUpdater = Kernel()->RequestInterface<IUpdater>();
#endif
	m_pHttp = Kernel()->RequestInterface<IHttp>();
	m_QmImeManager.Init(this);

	// Keep the stable profiler ID next to its component pointer so attribution cannot drift.
	const auto AddComponent = [&](CComponent *pComponent, const char *pPerfName) {
		m_vpAll.push_back(pComponent);
		m_vpAllPerfNames.push_back(pPerfName);
	};
	AddComponent(&m_Skins, "skins");
	AddComponent(&m_Skins7, "skins7");
	AddComponent(&m_CountryFlags, "country_flags");
	AddComponent(&m_MapImages, "map_images");
	AddComponent(&m_Effects, "effects");
	AddComponent(&m_SkinProfiles, "skin_profiles");
	AddComponent(&m_Binds, "binds");
	AddComponent(&m_Binds.m_SpecialBinds, "special_binds");
	AddComponent(&m_Controls, "controls");
	AddComponent(&m_Camera, "camera");
	AddComponent(&m_Sounds, "sounds");
	AddComponent(&m_Voting, "voting");
	AddComponent(&m_Particles, "particles");
	AddComponent(&m_RaceDemo, "race_demo");
	AddComponent(&m_Rainbow, "rainbow");
	AddComponent(&m_MapSounds, "map_sounds");
	AddComponent(&m_Censor, "censor");
	AddComponent(&m_Background, "background");
	AddComponent(&m_BackgroundParticles, "background_particles");
	AddComponent(&m_MapLayersBackground, "map_layers_background");
	AddComponent(&m_BgDraw, "background_draw");
	AddComponent(&m_Particles.m_RenderTrail, "particles_trail");
	AddComponent(&m_Particles.m_RenderTrailExtra, "particles_trail_extra");
	AddComponent(&m_Items, "items");
	AddComponent(&m_Trails, "trails");
	AddComponent(&m_Translate, "translate");
	AddComponent(&m_Ghost, "ghost");
	AddComponent(&m_QmClient, "qmclient");
	AddComponent(&m_FinishSummary, "finish_summary");
	AddComponent(&m_QmAxiomAutoLogin, "axiom_auto_login");
	AddComponent(&m_QmAxiomScores, "axiom_scores");
	AddComponent(&m_QmFriendLastSeen, "friend_last_seen");
	AddComponent(&m_QmChatEmoji, "chat_emoji");
	AddComponent(&m_QmMonitoring, "monitoring");
	AddComponent(&m_QmWaterHammerIndicator, "water_hammer_indicator");
	AddComponent(&m_QmWeaponTrajectory, "weapon_trajectory");
	AddComponent(&m_RankGhost, "rank_ghost");
	AddComponent(&m_TClient, "tclient");
	AddComponent(&m_FastPractice, "fast_practice");
	AddComponent(&m_Voice, "voice");
	AddComponent(&m_SystemMediaControls, "system_media_controls");
	AddComponent(&m_NeteaseIntegration, "netease_integration");
	AddComponent(&m_MusicLyricsIntegration, "music_lyrics_integration");
	AddComponent(&m_SpotifyIntegration, "spotify_integration");
	AddComponent(&m_LxMusicIntegration, "lxmusic_integration");
	AddComponent(&m_LyricsPresentation, "lyrics_presentation");
	AddComponent(&m_LyricsPresentation.m_RenderWorldLyricsBackground, "lyrics_world_background");
	AddComponent(&m_MusicAppWatcher, "music_app_watcher");
	AddComponent(&m_Players, "players");
	AddComponent(&m_MovingTilesBackground, "moving_tiles_background");
	AddComponent(&m_MapLayersForeground, "map_layers_foreground");
	AddComponent(&m_MovingTilesForeground, "moving_tiles_foreground");
	AddComponent(&m_LyricsPresentation.m_RenderWorldLyricsForeground, "lyrics_world_foreground");
	AddComponent(&m_Outlines, "outlines");
	AddComponent(&m_CollisionHitbox, "collision_hitbox");
	AddComponent(&m_QmCheckpointGuide, "checkpoint_guide");
	AddComponent(&m_QmSpeedupReverseHint, "speedup_reverse_hint");
	AddComponent(&m_Pet, "pet");
	AddComponent(&m_Particles.m_RenderExplosions, "particles_explosions");
	AddComponent(&m_NamePlates, "nameplates");
	AddComponent(&m_Particles.m_RenderExtra, "particles_extra");
	AddComponent(&m_Particles.m_RenderGeneral, "particles_general");
	AddComponent(&m_FreezeBars, "freeze_bars");
	AddComponent(&m_DamageInd, "damage_indicators");
	AddComponent(&m_PlayerIndicator, "player_indicator");
	AddComponent(&m_Mod, "mod");
	AddComponent(&m_CustomCommunities, "custom_communities");
	AddComponent(&m_PlayerPoints, "player_points");
	AddComponent(&m_Emoticon.m_RenderProjectiles, "emoticon_projectiles");
	AddComponent(&m_DemoCamera, "demo_camera");
	AddComponent(&m_Hud, "hud");
	AddComponent(&m_Emoticon, "emoticon");
	AddComponent(&m_BindChat, "bind_chat");
	AddComponent(&m_BindWheel, "bind_wheel");
	AddComponent(&m_WarList, "war_list");
	AddComponent(&m_StatusBar, "status_bar");
	AddComponent(&m_InfoMessages, "info_messages");
	AddComponent(&m_Chat, "chat");
	// 旁观选择器覆盖聊天和按键显示，菜单与计分板仍保留在上层。
	AddComponent(&m_InputOverlay, "input_overlay");
	AddComponent(&m_Spectator, "spectator");
	AddComponent(&m_QmHudNotifications, "hud_notifications");
	AddComponent(&m_Broadcast, "broadcast");
	AddComponent(&m_ImportantAlert, "important_alert");
	AddComponent(&m_DebugHud, "debug_hud");
	AddComponent(&m_TouchControls, "touch_controls");
	AddComponent(&m_Scoreboard, "scoreboard");
	// 手机观战触控层要压在计分板之上：面板打开时只留“关闭计分板”按钮，位置在右上角，
	// 必须画在面板之上才点得到。菜单/控制台/提示仍在它上面。
	AddComponent(&m_QmMobileSpectator, "mobile_spectator");
	AddComponent(&m_Statboard, "statboard");
	AddComponent(&m_Motd, "motd");
	AddComponent(&m_Menus, "menus");
	AddComponent(&m_PieMenu, "pie_menu");
	AddComponent(&m_CrossServerFollow, "cross_server_follow");
	AddComponent(&m_HudEditor, "hud_editor");
	AddComponent(&m_Scripting, "scripting");
	AddComponent(&m_KeyBinder, "key_binder");
	AddComponent(&m_GameConsole, "game_console");
	AddComponent(&m_MenuBackground, "menu_background");
	AddComponent(&m_UiEffects, "ui_effects");
	dbg_assert(m_vpAll.size() == m_vpAllPerfNames.size(), "component profiler IDs must stay aligned");

	// build the input stack
	m_vpInput.insert(m_vpInput.end(), {&m_KeyBinder, // this will take over all input when we want to bind a key
						  &m_Binds.m_SpecialBinds,
						  &m_GameConsole,
						  &m_Chat, // chat has higher prio, due to that you can quit it by pressing esc
						  &m_Scoreboard,
						  &m_Motd, // for pressing esc to remove it
						  &m_Spectator,
						  &m_BindWheel,
						  &m_Emoticon,
						  &m_ImportantAlert,
						  &m_Menus,
						  &m_PieMenu,
						  &m_HudEditor,
						  &m_TClient, // TClient repeat message
						  &m_Controls,
						  &m_QmMobileSpectator,
						  &m_TouchControls,
						  &m_Binds});

	// initialize client data
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		CClientData &Client = m_aClients[ClientId];
		Client.m_pGameClient = this;
		Client.m_ClientId = ClientId;
	}

	// add basic console commands
	IConsole *pConsole = m_pConsole;
	pConsole->Register("qm_hud_island_edge_margin", "?i[value]", CFGFLAG_CLIENT, ConDiscardLegacyHudIslandEdgeMargin, nullptr, "Ignored legacy Dynamic Island edge margin");
	// 兼容旧配置加载，但不再提供或保存已经移除的无限钩样式选择。
	pConsole->Register("qm_hook_countdown_flow_style", "?i[value]", CFGFLAG_CLIENT, ConDiscardLegacyHookCountdownFlowStyle, nullptr, "");
	pConsole->Register("team", "i[team-id]", CFGFLAG_CLIENT, ConTeam, this, "Switch team");
	pConsole->Register("kill", "", CFGFLAG_CLIENT, ConKill, this, "Kill yourself to restart");
	pConsole->Register("qm_self_kill_off", "", CFGFLAG_CLIENT, ConQmSelfKillOff, this, "Disable client-initiated self-kill (K key / kill command)");
	pConsole->Register("qm_self_kill_on", "", CFGFLAG_CLIENT, ConQmSelfKillOn, this, "Enable client-initiated self-kill (K key / kill command)");
	pConsole->Register("ready_change", "", CFGFLAG_CLIENT, ConReadyChange7, this, "Change ready state (0.7 only)");
	// 调试用：不计数、不写盘，直接预览启动赞助提醒浮层。
	pConsole->Register("qm_sponsor_nudge_preview", "", CFGFLAG_CLIENT, ConQmSponsorNudgePreview, this, "Preview the sponsor reminder without changing the launch count");

	// register game commands to allow the client prediction to load settings from the map
	pConsole->Register("tune", "s[tuning] ?f[value]", CFGFLAG_GAME, ConTuneParam, this, "Tune variable to value");
	pConsole->Register("tune_zone", "i[zone] s[tuning] f[value]", CFGFLAG_GAME, ConTuneZone, this, "Tune in zone a variable to value");
	pConsole->Register("mapbug", "s[mapbug]", CFGFLAG_GAME, ConMapbug, this, "Enable map compatibility mode using the specified bug (example: grenade-doubleexplosion@ddnet.tw)");

	for(auto &pComponent : m_vpAll)
		pComponent->OnInterfacesInit(this);

	m_LocalServer.OnInterfacesInit(this);

	// let all the other components register their console commands
	for(auto &pComponent : m_vpAll)
		pComponent->OnConsoleInit();

	pConsole->Chain("cl_languagefile", ConchainLanguageUpdate, this);

	pConsole->Chain("player_name", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player_clan", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player_country", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player_use_custom_color", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player_color_body", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player_color_feet", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player_skin", ConchainSpecialInfoupdate, this);

	pConsole->Chain("player7_skin", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_skin_body", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_skin_marking", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_skin_decoration", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_skin_hands", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_skin_feet", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_skin_eyes", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_color_body", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_color_marking", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_color_decoration", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_color_hands", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_color_feet", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_color_eyes", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_use_custom_color_body", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_use_custom_color_marking", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_use_custom_color_decoration", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_use_custom_color_hands", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_use_custom_color_feet", ConchainSpecialInfoupdate, this);
	pConsole->Chain("player7_use_custom_color_eyes", ConchainSpecialInfoupdate, this);

	pConsole->Chain("dummy_name", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy_clan", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy_country", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy_use_custom_color", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy_color_body", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy_color_feet", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy_skin", ConchainSpecialDummyInfoupdate, this);

	pConsole->Chain("dummy7_skin", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_skin_body", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_skin_marking", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_skin_decoration", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_skin_hands", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_skin_feet", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_skin_eyes", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_color_body", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_color_marking", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_color_decoration", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_color_hands", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_color_feet", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_color_eyes", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_use_custom_color_body", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_use_custom_color_marking", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_use_custom_color_decoration", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_use_custom_color_hands", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_use_custom_color_feet", ConchainSpecialDummyInfoupdate, this);
	pConsole->Chain("dummy7_use_custom_color_eyes", ConchainSpecialDummyInfoupdate, this);

	pConsole->Chain("cl_skin_download_url", ConchainRefreshSkins, this);
	pConsole->Chain("cl_skin_community_download_url", ConchainRefreshSkins, this);
	pConsole->Chain("cl_skin_prefix", ConchainRefreshSkins, this);
	pConsole->Chain("cl_download_skins", ConchainRefreshSkins, this);
	pConsole->Chain("cl_download_community_skins", ConchainRefreshSkins, this);
	pConsole->Chain("qm_download_ddstats_skins", ConchainRefreshSkins, this);
	pConsole->Chain("qm_ddstats_skin_download_url", ConchainRefreshSkins, this);
	pConsole->Chain("cl_vanilla_skins_only", ConchainRefreshSkins, this);
	pConsole->Chain("events", ConchainRefreshEventSkins, this);

	pConsole->Chain("cl_dummy", ConchainSpecialDummy, this);

	pConsole->Chain("cl_menu_map", ConchainMenuMap, this);
}

// 旧配置名已在读取层兼容；这里只保留跳跃提示旧默认文案的一次性迁移。
static void MigrateJumpHintConfig()
{
	// 默认文案中文化后只替换「原封不动的英文默认」并关掉三跳提示一次。
	MigrateJumpHintDefaults(g_Config.m_QmJumpHintDefaultsMigrated, g_Config.m_QmJumpHint, g_Config.m_QmJumpHintText, sizeof(g_Config.m_QmJumpHintText));
}

// 设置页预热以前默认关闭，第一次打开图像页会整帧冻结（实测 435ms），而几乎没有
// 用户知道这条配置存在，存档里的 0 基本都不是主动关闭。这里一次性改成打开；
// 之后用户在设置里的选择不再被覆盖。
static void MigrateSettingsPrewarmDefault()
{
	if(g_Config.m_QmSettingsPrewarmMigrated)
		return;
	g_Config.m_QmSettingsPrewarm = 1;
	g_Config.m_QmSettingsPrewarmMigrated = 1;
}

// 昵称显示从 cl_nameplates / cl_nameplates_own 两开关改成 qm_nameplate_show_scope 六档。
// 远程直接换档、不做迁移，原本关掉名牌的玩家升级后会突然看到所有人；这里把旧意图
// 一次性映射到对应档位，之后用户在新分段控件里的选择不再被覆盖。
static void MigrateNameplateShowScopeConfig()
{
	if(g_Config.m_QmNameplateShowScopeMigrated)
		return;
	g_Config.m_QmNameplateShowScope = QmNameplateShowScopeFromLegacyFlags(g_Config.m_ClNamePlates != 0, g_Config.m_ClNamePlatesOwn != 0);
	g_Config.m_QmNameplateShowScopeMigrated = 1;
}

static void GenerateTimeoutCode(char *pTimeoutCode)
{
	if(pTimeoutCode[0] == '\0' || str_comp(pTimeoutCode, "hGuEYnfxicsXGwFq") == 0)
	{
		for(unsigned int i = 0; i < 16; i++)
		{
			if(rand() % 2)
				pTimeoutCode[i] = (char)((rand() % ('z' - 'a' + 1)) + 'a');
			else
				pTimeoutCode[i] = (char)((rand() % ('Z' - 'A' + 1)) + 'A');
		}
	}
}

static char gs_aLoadedLanguageFile[sizeof(g_Config.m_ClLanguagefile)] = {};

void CGameClient::InitializeLanguage()
{
	// set the language
	g_Localization.LoadIndexfile(Storage(), Console());
	if(g_Config.m_ClShowWelcome)
		g_Localization.SelectDefaultLanguage(Console(), g_Config.m_ClLanguagefile, sizeof(g_Config.m_ClLanguagefile));
	const bool Loaded = g_Localization.Load(g_Config.m_ClLanguagefile, Storage(), Console());
	if(Loaded)
		str_copy(gs_aLoadedLanguageFile, g_Config.m_ClLanguagefile);
	else
		str_copy(g_Config.m_ClLanguagefile, gs_aLoadedLanguageFile);
}

void CGameClient::ForceUpdateConsoleRemoteCompletionSuggestions()
{
	m_GameConsole.ForceUpdateRemoteCompletionSuggestions();
}

void CGameClient::OnInit()
{
	const int64_t OnInitStart = time_get();
	IClient *pClient = m_pClient;

	// 在首次绘制前处理跳跃提示默认文案。
	MigrateJumpHintConfig();
	MigrateNameplateShowScopeConfig();
	MigrateSettingsPrewarmDefault();

	// 启动赞助提醒：跨过阈值才写盘，避免每次启动都重写配置文件。
	{
		const int NudgeLaunchCount = qm_sponsor_nudge::OnLaunch(
			&g_Config.m_QmLaunchCount, &g_Config.m_QmSponsorNudgeAt, qm_sponsor_nudge::RandomFirstExtraOffset());
		if(NudgeLaunchCount > 0)
		{
			m_QmSponsorNudgeLaunchCount = NudgeLaunchCount;
			m_QmSponsorNudgeVisible = true;
			ConfigManager()->Save();
		}
	}

	// Initialize config tags system
	InitConfigTags();

	pClient->SetLoadingCallback([this](IClient::ELoadingCallbackDetail Detail) {
		const char *pTitle;
		if(Detail == IClient::LOADING_CALLBACK_DETAIL_DEMO || DemoPlayer()->IsPlaying())
		{
			pTitle = Localize("Preparing demo playback");
		}
		else
		{
			pTitle = Localize("Connected");
		}

		const char *pMessage;
		switch(Detail)
		{
		case IClient::LOADING_CALLBACK_DETAIL_MAP:
			pMessage = Localize("Loading map file from storage");
			break;
		case IClient::LOADING_CALLBACK_DETAIL_DEMO:
			pMessage = Localize("Loading demo file from storage");
			break;
		default:
			dbg_assert_failed("Invalid callback loading detail");
		}
		m_Menus.RenderLoading(pTitle, pMessage, 0);
	});

	m_pGraphics = Kernel()->RequestInterface<IGraphics>();
	// 设备重建后引擎会广播「图形资源已重置」，这里负责把游戏侧资源重新建起来。
	// 注意必须早于任何资源加载：需要在 OnInit 的资产加载之前完成注册。
	Graphics()->AddGraphicsResourcesResetListener([this]() { OnGraphicsResourcesReset(); });

	// propagate pointers
	m_UI.Init(Kernel());
	m_UI.SetOnBackButtonPressedCallback([this]() {
		m_BackButtonHandledKeyBind = m_KeyBinder.HasPendingKeyReader();
		if(m_BackButtonHandledKeyBind)
			m_KeyBinder.AbortPendingKey();
	});
	m_UI.SetDispatchInputCallback([this](const IInput::CEvent &Event) {
		if(m_BackButtonHandledKeyBind)
		{
			if(Event.m_Flags & IInput::FLAG_RELEASE)
				m_BackButtonHandledKeyBind = false;
			return;
		}
		OnInput(Event);
	});
	m_UiRuntimeV2.Init(this);
	m_UI.SetQmAnimationRuntime(&m_UiRuntimeV2.AnimRuntime());
	m_UI.InitTooltips(this);
	m_RenderTools.Init(Graphics(), TextRender(), this); // TClient
	m_RenderMap.Init(Graphics(), TextRender());
	m_AppliedQmUiIconWeight = NormalizeQmIconWeight(g_Config.m_QmUiIconWeight);

	if(GIT_SHORTREV_HASH)
	{
		str_format(m_aDDNetVersionStr, sizeof(m_aDDNetVersionStr), "%s %s (%s)", CLIENT_NAME, CLIENT_RELEASE_VERSION, GIT_SHORTREV_HASH);
	}
	else
	{
		str_format(m_aDDNetVersionStr, sizeof(m_aDDNetVersionStr), "%s %s", CLIENT_NAME, CLIENT_RELEASE_VERSION);
	}

	// TODO: this should be different
	// setup item sizes
	for(int i = 0; i < NUM_NETOBJTYPES; i++)
		pClient->SnapSetStaticsize(i, m_NetObjHandler.GetObjSize(i));
	// HACK: only set static size for items, which were available in the first 0.7 release
	// so new items don't break the snapshot delta
	static const int OLD_NUM_NETOBJTYPES = 23;
	for(int i = 0; i < OLD_NUM_NETOBJTYPES; i++)
		pClient->SnapSetStaticsize7(i, m_NetObjHandler7.GetObjSize(i));

	if(!TextRender()->LoadFonts())
	{
		pClient->AddWarning(SWarning(Localize("Some fonts could not be loaded. Check the local console for details.")));
	}
	TextRender()->SetFontLanguageVariant(g_Config.m_ClLanguagefile);

	// 不在主题背景初始化前呈现中间帧。字体加载后的这次 Swap 会把清屏色
	// 直接显示出来，随后主题地图加载完成又切回主题，启动时就会看到灰屏。

	const char *pLoadingDDNetCaption = Localize("Loading DDNet Client");
	const char *pLoadingMessageComponents = Localize("Initializing components");
	const char *pLoadingMessageComponentsSpecial = Localize("Why are you slowmo replaying to read this?");
	char aLoadingMessage[256];

	int LoadingTotal = g_pData->m_NumImages + ComponentCount();
	if(!g_Config.m_ClThreadsoundloading)
		LoadingTotal += g_pData->m_NumSounds;
	m_Menus.StartLoading(LoadingTotal);

	// QmClient: 组件 OnInit 按添加顺序逆序执行，m_MenuBackground 排在列表后段，
	// 主题背景要等若干个组件初始化后才就绪——最前面的加载帧只能用占位背景，
	// 与主题就绪后的帧交替就是启动阶段的背景闪动。这里提前同步加载主题背景
	//（本地小地图，耗时很小），让第一个加载帧就能使用主题背景。
	// OnInit 已做幂等保护，组件循环里的再次调用不会重复初始化。
	m_MenuBackground.OnInit();
	// 主题背景已经就绪，后续组件加载帧可以安全呈现。
	// 显示模式枚举必须在这里完成：SDL 首次枚举会同步初始化显示后端，放到设置页
	// 或后台预算里会直接冻结动态加载背景和鼠标响应。此时第一个加载帧尚未呈现，
	// 阻塞只增加启动绝对耗时，不会制造玩家可见的掉帧。
	{
		CPerfTimer VideoModeTimer(QmPerfEnabled());
		Graphics()->PrewarmVideoModes();
		if(QmPerfEnabled())
			QmPerfLogStage("perf/connect", "video_modes_prewarm", VideoModeTimer.ElapsedMs(), true, Client(), "startup");
	}

	// init all components
	int SkippedComps = 1;
	int CompCounter = 1;
	const int NumComponents = ComponentCount();
	for(int i = NumComponents - 1; i >= 0; --i)
	{
		m_vpAll[i]->OnInit();
		// try to render a frame after each component, also flushes GPU uploads
		if(m_Menus.IsInit())
		{
			str_format(aLoadingMessage, std::size(aLoadingMessage), "%s [%d/%d]", CompCounter == NumComponents ? pLoadingMessageComponentsSpecial : pLoadingMessageComponents, CompCounter, NumComponents);
			m_Menus.RenderLoading(pLoadingDDNetCaption, aLoadingMessage, SkippedComps);
			SkippedComps = 1;
		}
		else
		{
			++SkippedComps;
		}
		++CompCounter;
	}

	m_GameSkinLoaded = false;
	m_ParticlesSkinLoaded = false;
	m_SpawnEventsProcessed = 0;
	m_SpawnEffectsDispatched = 0;
	m_SpawnEffectsFiltered = 0;
	m_SpawnParticleAddFailures = 0;
	m_EmoticonsSkinLoaded = false;
	m_HudSkinLoaded = false;

	// setup load amount, load textures
	const char *pLoadingMessageAssets = Localize("Initializing assets");
	// 测试专用：IME 渐变圆角 SDF 的像素回归探针。玩家不可触发，避免屏幕上出现测试色块。
	m_QmImeGradientProbeEnabled = std::getenv("QMCLIENT_TEST_IME_GRADIENT_PROBE") != nullptr;
	// 测试专用：逐项延迟可复现总加载超过看门狗阈值，以及单项真正停滞的两条路径。
	const char *pTestAssetDelay = std::getenv("QMCLIENT_TEST_ASSET_LOAD_DELAY_MS");
	const int TestAssetDelayMs = pTestAssetDelay != nullptr ? std::clamp(str_toint(pTestAssetDelay), 0, 20000) : 0;
	const auto AssetLoadStart = time_get_nanoseconds();
	if(TestAssetDelayMs > 0)
		log_info("test/loading", "assets_begin delay_ms=%d", TestAssetDelayMs);
	LoadInitialGraphicsAssets([&]() {
		if(TestAssetDelayMs > 0)
			std::this_thread::sleep_for(std::chrono::milliseconds(TestAssetDelayMs));
		m_Menus.RenderLoading(pLoadingDDNetCaption, pLoadingMessageAssets, 1);
	});
	if(TestAssetDelayMs > 0)
		log_info("test/loading", "assets_complete elapsed_ms=%" PRId64, (int64_t)std::chrono::duration_cast<std::chrono::milliseconds>(time_get_nanoseconds() - AssetLoadStart).count());
	m_LastBlankAssetFallback = g_Config.m_QmBlankAssetFallback;

	m_GameWorld.Init(Collision(), m_aTuningList, &m_MapBugs);
	if(!m_pJellyTee)
		m_pJellyTee = std::make_unique<CQmJelly>(this);
	OnReset();

	// Set free binds to DDRace binds if it's active
	m_Binds.SetDDRaceBinds(true);

	GenerateTimeoutCode(g_Config.m_ClTimeoutCode);
	GenerateTimeoutCode(g_Config.m_ClDummyTimeoutCode);

	// Aggressively try to grab window again since some Windows users report
	// window not being focused after starting client.
	Graphics()->SetWindowGrab(true);

	// 加载界面内完成有限图标字号计划；每次最多 24 个且 1ms 后让出，始终刷新 loading。
	// 慢设备超过 250ms 的总预算时，由后续帧继续执行，启动不会无限阻塞。
	const int64_t IconWarmupStart = time_get();
	do
	{
		m_Menus.RenderLoading(pLoadingDDNetCaption, pLoadingMessageAssets, 0);
		// worker 路径只做排队，单步可以显著放大；同步兜底仍保持 24 个/ms。
		PrewarmQmIconGlyphs(TextRender()->QmGlyphWorkerEnabled() ? 512 : 24, time_freq() / 1000);
		// 没有渲染帧可借用时手动提交/发布，让队列在启动期持续排空。
		TextRender()->QmTextFrameEnd();
	} while(!m_QmIconPrewarm.Complete() && time_get() - IconWarmupStart < time_freq() / 4);
	// 实体纹理首次进服原本会在资源准备帧同步构建（实测单次约 219ms）。
	// 现在这里只发起 worker 解码，下面的 loading 泵按刷新率逐层上传；
	// 超过启动预算的部分留到正常帧继续，GetEntities 仍保留同步兜底。
	m_Menus.RenderLoading(pLoadingDDNetCaption, pLoadingMessageAssets, 0);
	m_MapImages.PrewarmEntities();
	PrewarmSettingsRuntimeCachesDuringLoading(pLoadingDDNetCaption, pLoadingMessageAssets);

	CChecksumData *pChecksum = Client()->ChecksumData();
	pChecksum->m_SizeofGameClient = sizeof(*this);
	pChecksum->m_NumComponents = m_vpAll.size();
	for(size_t i = 0; i < m_vpAll.size(); i++)
	{
		if(i >= std::size(pChecksum->m_aComponentsChecksum))
		{
			break;
		}
		int Size = m_vpAll[i]->Sizeof();
		pChecksum->m_aComponentsChecksum[i] = Size;
	}

	m_Menus.FinishLoading();
	log_trace("gameclient", "initialization finished after %.2fms", (time_get() - OnInitStart) * 1000.0f / (float)time_freq());
}

void CGameClient::ShowSponsorNudgePreview()
{
	// 预览只驱动浮层显示，不动 qm_launch_count / qm_sponsor_nudge_at，
	// 所以反复预览不会影响真实的提醒节奏。
	m_QmSponsorNudgeLaunchCount = g_Config.m_QmSponsorNudgeAt;
	m_QmSponsorNudgeVisible = true;
}

void CGameClient::ShowSponsorNudgeFarewell()
{
	// 只在本会话提示一次；总开关已经落盘，这是「问一句」而不是「拦一次」。
	m_QmSponsorNudgeFarewell = true;
}

void CGameClient::DismissSponsorNudge(bool Permanent)
{
	m_QmSponsorNudgeVisible = false;
	m_QmSponsorNudgeLaunchCount = 0;
	m_QmSponsorNudgeFarewell = false;
	if(!Permanent)
		return;

	g_Config.m_QmSponsorNudge = 0;
	ConfigManager()->Save();
}

void CGameClient::OpenSponsorPage()
{
	g_Config.m_UiSettingsPage = CMenus::SETTINGS_QMCLIENT;
	m_Menus.m_QmClientSettingsTab = CMenus::QMCLIENT_SETTINGS_TAB_CONTRIBUTORS;
	m_Menus.SetMenuPage(CMenus::PAGE_SETTINGS);
}

void CGameClient::PrewarmSettingsRuntimeCachesDuringLoading(const char *pLoadingCaption, const char *pLoadingMessage)
{
	const bool SettingsPrewarmEnabled = g_Config.m_QmSettingsPrewarm != 0;

	// 全量计划收集和容器构建由菜单 OnUpdate 的逐帧预算继续；这里只保留一个
	// 有上限的 worker 泵，主线程不做同步字形光栅化，loading 背景仍按刷新率呈现。
	// 可见页仍由同步路径保证首帧字形完整，worker 只服务不可见预热。
	if(SettingsPrewarmEnabled)
		m_Menus.PrewarmSettingsPages();
	// 这里刷新一次 loading，让上面的缓存初始化有可见反馈。
	m_Menus.RenderLoading(pLoadingCaption, pLoadingMessage, 0);
	// 启动阶段优先把设置页静态字形需求交给 worker，再补上次会话的最近 miss。
	// 主线程在循环里只做提交/发布和 loading 背景呈现，不调同步光栅化；有
	// 250ms 上限，跑不完的部分留给正常帧继续，绝不为预热阻塞首帧。
	const bool WorkerEnabled = SettingsPrewarmEnabled && TextRender()->QmGlyphWorkerEnabled();
	// 加载阶段允许 worker 使用更多并发，尽快排空首屏字形；RAII 保证无论
	// 从哪个分支退出都恢复常规节流，不影响进入游戏后的文件/网络任务。
	struct SStartupGlyphBurstScope
	{
		ITextRender *m_pTextRender;
		explicit SStartupGlyphBurstScope(ITextRender *pTextRender) :
			m_pTextRender(pTextRender)
		{
			if(m_pTextRender != nullptr)
				m_pTextRender->QmSetGlyphPrewarmBurst(true);
		}
		~SStartupGlyphBurstScope()
		{
			if(m_pTextRender != nullptr)
				m_pTextRender->QmSetGlyphPrewarmBurst(false);
		}
	};
	const SStartupGlyphBurstScope StartupGlyphBurst(WorkerEnabled ? TextRender() : nullptr);
	// 历史集合最多有 4096 项，全部塞进处理器会让图集在启动时就接近满容量。
	// 启动阶段只取一小批做“首屏命中”，其余留给后续空闲预算，不能让预热
	// 反过来触发 4096→8192 的整表重建。
	// 1024 只是 worker 单波挂起上限，不是启动静态计划的总需求；计划本身约
	// 1083 个不同字形，按 1024 截断会把首屏标题/卡片字形留到可见帧同步光栅化。
	// 给到两波（2048），仍远低于历史 4096 的图集风险，但足以覆盖静态计划。
	constexpr int STARTUP_GLYPH_PREWARM_LIMIT = static_cast<int>(QM_GLYPH_WORKER_PENDING_CAPACITY) * 2;
	const int StartupGlyphLimit = SettingsPrewarmEnabled ? STARTUP_GLYPH_PREWARM_LIMIT : 0;
	int GlyphBatches = 0;
	int GlyphRequested = 0;
	int GlyphProcessed = 0;
	int GlyphQueued = 0;
	int StaticGlyphBatches = 0;
	int StaticGlyphQueued = 0;
	int StaticGlyphRemainingBatches = 0;
	int StaticGlyphCalls = 0;
	bool StaticGlyphSourceComplete = !WorkerEnabled;
	int StartupTextSteps = 0;
	int StartupTextBuilt = 0;
	int StartupVisibleMissing = -1;
	int StartupTextNoProgressSteps = 0;
	const char *pStartupStopReason;
	int GlyphPumps = 0;
	const int64_t GlyphPrewarmStart = time_get_nanoseconds().count();
	int LoadingRefreshRate = Graphics() != nullptr ? Graphics()->ScreenRefreshRate() : 0;
	if(!in_range(LoadingRefreshRate, 1, 1000))
		LoadingRefreshRate = in_range(g_Config.m_GfxScreenRefreshRate, 1, 1000) ? g_Config.m_GfxScreenRefreshRate : 60;
	// 实体纹理每层都要上传一次，不能因为 0.5ms 轮询就在同一个显示帧里连做四层。
	// 按显示器刷新周期推进，背景帧和实体构建各自保持稳定节奏。
	const int64_t EntityStepIntervalNs = 1000000000LL / LoadingRefreshRate;
	int64_t NextEntityStepNs = 0;
	int64_t NextTextStepNs = 0;
	int64_t NextVisibleCheckNs = 0;
	constexpr int64_t MAX_STARTUP_PREWARM_NS = 250 * 1000 * 1000LL;
	while(true)
	{
		const int64_t NowNs = time_get_nanoseconds().count();
		const int GlyphPendingNow = TextRender()->QmGlyphWorkerPendingCount();
		const bool GlyphLimitExhausted = GlyphRequested >= StartupGlyphLimit;
		const bool StaticGlyphExhausted = !WorkerEnabled || StaticGlyphSourceComplete || GlyphLimitExhausted;
		const bool RecentGlyphExhausted = !WorkerEnabled || TextRender()->QmRecentGlyphPrewarmComplete() || GlyphLimitExhausted;
		const bool GlyphSourceExhausted = StaticGlyphExhausted && RecentGlyphExhausted;
		const bool GlyphIdle = !WorkerEnabled || (GlyphPendingNow == 0 && GlyphSourceExhausted);
		if(NowNs >= NextVisibleCheckNs)
		{
			StartupVisibleMissing = m_Menus.CountMissingVisibleSettingsMenuTextPoolItems();
			NextVisibleCheckNs = NowNs + 5 * 1000 * 1000LL;
		}
		const bool StartupTextReady = StartupVisibleMissing == 0;
		// 字形排空、可见页就绪、整份设置计划也消费完，才算启动预建结束。
		// 只等可见页会在其它设置页留下冷容器，切页时又回到可见帧现场建。
		const bool StartupTextPlanDrained = m_Menus.SettingsTextPlanCursorRemaining() == 0;
		if(GlyphIdle && StartupTextReady && StartupTextPlanDrained && m_MapImages.EntitiesPrewarmFinished())
		{
			pStartupStopReason = "ready";
			break;
		}
		if(NowNs - GlyphPrewarmStart >= MAX_STARTUP_PREWARM_NS)
		{
			pStartupStopReason = "deadline";
			break;
		}

		if(WorkerEnabled && !GlyphLimitExhausted)
		{
			if(!StaticGlyphSourceComplete)
			{
				const int Request = minimum(256, StartupGlyphLimit - GlyphRequested);
				const CMenus::SSettingsTextGlyphPrewarmStats StaticStats = m_Menus.PrewarmSettingsTextGlyphs(4, Request);
				++StaticGlyphCalls;
				StaticGlyphBatches += StaticStats.m_Batches;
				StaticGlyphQueued += StaticStats.m_NewlyQueued;
				StaticGlyphRemainingBatches = StaticStats.m_RemainingBatches;
				GlyphBatches += StaticStats.m_Batches;
				GlyphRequested += StaticStats.m_NewlyQueued;
				StaticGlyphSourceComplete = StaticStats.m_Complete;
			}
			// 静态计划已排空后再用最近 miss 补剩余容量；两者共用同一上限。
			if(StaticGlyphSourceComplete && TextRender()->QmGlyphWorkerPendingCount() == 0 &&
				!TextRender()->QmRecentGlyphPrewarmComplete() && GlyphRequested < StartupGlyphLimit)
			{
				const int Request = minimum(256, StartupGlyphLimit - GlyphRequested);
				const int PendingBefore = TextRender()->QmGlyphWorkerPendingCount();
				const int Done = TextRender()->QmPrewarmRecentGlyphs(Request);
				GlyphProcessed += Done;
				GlyphRequested += Done;
				if(Done > 0)
					++GlyphBatches;
				const int PendingAfter = TextRender()->QmGlyphWorkerPendingCount();
				GlyphQueued += maximum(0, PendingAfter - PendingBefore);
			}
		}
		TextRender()->QmTextFrameEnd();
		if(SettingsPrewarmEnabled && NowNs >= NextTextStepNs)
		{
			// 字形已交给 worker，主线程只做容器构建；每步给足 token，
			// 仍由 1 ms 步预算把关，不会把加载画面拖成低帧。
			const int Built = m_Menus.PrebuildSettingsTextPoolDuringStartup(32);
			StartupTextBuilt += Built;
			StartupTextNoProgressSteps = Built > 0 ? 0 : StartupTextNoProgressSteps + 1;
			NextTextStepNs = NowNs + EntityStepIntervalNs;
			++StartupTextSteps;
			// 可见首屏一直补不齐时不能无限拖住加载画面：字形空闲且连续
			// 多个显示周期没有新容器，说明计划键或布局已经漂移，留给首帧
			// 同步路径处理，并把这个状态写进启动日志。
			if(GlyphIdle && !StartupTextReady && StartupTextNoProgressSteps >= 16)
			{
				StartupVisibleMissing = m_Menus.CountMissingVisibleSettingsMenuTextPoolItems();
				pStartupStopReason = "text_stalled";
				break;
			}
		}
		if(NowNs >= NextEntityStepNs)
		{
			m_MapImages.AdvanceEntitiesPrewarm();
			NextEntityStepNs = NowNs + EntityStepIntervalNs;
		}
		m_Menus.RenderLoading(pLoadingCaption, pLoadingMessage, 0);
		++GlyphPumps;
		std::this_thread::sleep_for(std::chrono::microseconds(500));
	}
	const int GlyphPending = TextRender()->QmGlyphWorkerPendingCount();
	const bool GlyphComplete = StaticGlyphSourceComplete && TextRender()->QmRecentGlyphPrewarmComplete() && GlyphPending == 0;
	const size_t GlyphRemaining = TextRender()->QmRecentGlyphPrewarmRemaining();
	const size_t AtlasDimension = TextRender()->QmGlyphAtlasDimension();
	const int AtlasGrowths = TextRender()->QmGlyphAtlasGrowthCount();
	const double GlyphElapsedMs = (double)(time_get_nanoseconds().count() - GlyphPrewarmStart) / 1000000.0;
	char aGlyphPayload[896];
	str_format(aGlyphPayload, sizeof(aGlyphPayload),
		"event=startup_glyph_prewarm enabled=%d worker=%d burst=%d limit=%d requested=%d processed=%d batches=%d queued=%d static_calls=%d static_batches=%d static_queued=%d static_remaining_batches=%d static_complete=%d recent_processed=%d recent_remaining=%zu text_steps=%d text_built=%d visible_missing=%d startup_text_ready=%d stop_reason=%s pumps=%d pending=%d complete=%d atlas_dim=%zu atlas_growths=%d elapsed_ms=%.2f",
		SettingsPrewarmEnabled ? 1 : 0, WorkerEnabled ? 1 : 0, WorkerEnabled ? 1 : 0, StartupGlyphLimit, GlyphRequested, GlyphProcessed, GlyphBatches, GlyphQueued,
		StaticGlyphCalls, StaticGlyphBatches, StaticGlyphQueued, StaticGlyphRemainingBatches, StaticGlyphSourceComplete ? 1 : 0, GlyphProcessed,
		GlyphRemaining, StartupTextSteps, StartupTextBuilt, StartupVisibleMissing, StartupVisibleMissing == 0 ? 1 : 0,
		pStartupStopReason, GlyphPumps, GlyphPending, GlyphComplete ? 1 : 0, AtlasDimension, AtlasGrowths, GlyphElapsedMs);
	dbg_msg("perf/settings-warmup", "%s", aGlyphPayload);
	if(QmPerfEnabled())
		QmPerfLogPayload("perf/settings-warmup", aGlyphPayload, Client(), "settings:tee");
	if(StartupVisibleMissing != 0)
		m_Menus.LogSettingsStartupVisibleGaps();
	LogSettingsLoadingPrewarmEvent(Client(), "startup_text_prewarm_deferred", 0, 1, 0, 0, 0, 0,
		m_Menus.SettingsTextPrebuildRemaining(), m_Menus.SettingsTextContainerCount(),
		m_Menus.SettingsTextPlanCollectionRemaining() == 0 ? 1 : 0, GlyphElapsedMs);
}

void CGameClient::CancelConnectionResourcePreparation()
{
	if(m_ConnectionResourcePreparation.NeedsCleanup())
	{
		m_MapLayersBackground.UnloadMap();
		m_MapLayersForeground.UnloadMap();
		m_MapImages.Unload();
	}
	m_DesignTileSkips = {};
	m_ConnectionResourcePreparation.Cancel();
}

void CGameClient::OnConnectionResourceUpdate()
{
	if(!m_ConnectionResourcePreparation.Pending())
		return;
	if(Client()->State() != IClient::STATE_LOADING)
	{
		CancelConnectionResourcePreparation();
		return;
	}

	const bool Trace = QmPerfEnabled();
	CPerfTimer Timer(Trace);
	const bool MapSoundsReady = m_MapSounds.PollDecode();
	const auto Deadline = CMapLoadTask::TClock::now() + std::chrono::milliseconds(2);
	bool DataReady = false;
	const auto Prepare = [&] {
		if(!m_MapImages.ImagesReady())
			m_MapImages.AdvanceImageLoad();

		// 等贴图解码时可以先做装饰层跳距，创建图层时再读取已经就绪的纹理句柄。
		if(!m_DesignTileSkips.Done() && CMapLoadTask::TClock::now() < Deadline)
		{
			CPerfTimer SkipTimer(Trace);
			m_DesignTileSkips.RunUntil(Deadline);
			if(Trace)
				QmPerfLogStage("perf/connect", "map_design_tile_skips", SkipTimer.ElapsedMs(), true, Client());
		}
		DataReady = m_MapImages.ImagesReady() && m_DesignTileSkips.Done() && MapSoundsReady;
		if(DataReady && Graphics()->IsIdle() && CMapLoadTask::TClock::now() < Deadline)
		{
			if(!m_MapLayersBackground.IsMapLoaded())
				m_MapLayersBackground.AdvanceMapLoad(1, Deadline);
			else if(!m_MapLayersForeground.IsMapLoaded())
				m_MapLayersForeground.AdvanceMapLoad(1, Deadline);
		}
	};
	if(!m_ConnectionResourcePreparation.TryPrepare(Prepare))
		return;
	// 实体纹理也是进服首帧的可见资源。若尚未逐层上传完，继续停留在 loading
	// 画面（背景仍按刷新率推进），不要先进入游戏再在首帧同步补建。
	const bool EntityResourcesReady = m_MapImages.EntitiesPrewarmFinished();
	if(m_ConnectionResourcePreparation.CompleteWhenReady(DataReady && EntityResourcesReady,
		   m_MapLayersBackground.IsMapLoaded(), m_MapLayersForeground.IsMapLoaded()))
		FinishConnectionResourcePreparation();
	LogPerfStage(this, "connection_resource_prepare", Timer.ElapsedMs());
}

void CGameClient::OnUpdate()
{
	CPerfTimer UpdateTimer(QmPerfEnabled());
	{
		CPerfTimer Timer(QmPerfEnabled());
		m_LocalServer.Update();
		m_QmUpdatePhaseTimes.m_LocalServerMs = Timer.ElapsedMs();
		LogPerfStage(this, "onupdate_local_server", m_QmUpdatePhaseTimes.m_LocalServerMs);
	}
	// 返回客户端后先交接输入，再向组件分发这一帧的事件。
	m_QmImeManager.SetClientOwnership(true);
	// 字体配置变化通过统一窗口失效路径清理缓存。
	{
		CPerfTimer Timer(QmPerfEnabled());
		SyncQmUiIconWeight();
		SyncQmCustomFontWeight();
		m_QmUpdatePhaseTimes.m_SyncFontMs = Timer.ElapsedMs();
		LogPerfStage(this, "onupdate_sync_font_weight", m_QmUpdatePhaseTimes.m_SyncFontMs);
	}
	{
		CPerfTimer Timer(QmPerfEnabled());
		PrewarmQmIconGlyphs(24, time_freq() / 1000);
		m_QmUpdatePhaseTimes.m_PrewarmIconsMs = Timer.ElapsedMs();
		LogPerfStage(this, "onupdate_prewarm_icon_glyphs", m_QmUpdatePhaseTimes.m_PrewarmIconsMs);
	}
	// 实体纹理解码在 worker，主线程每帧最多构建一层并上传，避免进服首帧长阻塞。
	{
		CPerfTimer Timer(QmPerfEnabled());
		m_MapImages.AdvanceEntitiesPrewarm();
		m_QmUpdatePhaseTimes.m_EntitiesPrewarmMs = Timer.ElapsedMs();
		LogPerfStage(this, "onupdate_entities_prewarm", m_QmUpdatePhaseTimes.m_EntitiesPrewarmMs);
	}

	const bool TeeSettingsActive = m_Menus.IsSettingsPageActive() && g_Config.m_UiSettingsPage == CMenus::SETTINGS_TEE;
	const bool AssetsSettingsActive = m_Menus.IsSettingsPageActive() && g_Config.m_UiSettingsPage == CMenus::SETTINGS_ASSETS;
	{
		CPerfTimer Timer(QmPerfEnabled());
		m_Skins.PrepareSettingsThroughputForFrame();
		m_QmUpdatePhaseTimes.m_SkinsPrepareMs = Timer.ElapsedMs();
		LogPerfStage(this, "onupdate_skins_prepare", m_QmUpdatePhaseTimes.m_SkinsPrepareMs);
	}
	const int FrameGpuUploadLimit = m_Menus.SettingsGpuUploadLimitForFrame(TeeSettingsActive, AssetsSettingsActive, m_Skins.SettingsGpuUploadLimiterUnitsForFrame());
	const int FrameSkinUploadBudget = TeeSettingsActive ? m_Skins.SettingsGpuUploadFrameBudgetForFrame() : -1;
	m_GpuUploadLimiter.OnFrameStart(FrameGpuUploadLimit);
	m_Menus.ResetSettingsFrameBudgetForFrame(TeeSettingsActive, AssetsSettingsActive, FrameSkinUploadBudget);

	{
		CPerfTimer Timer(QmPerfEnabled());
		HandleLanguageChanged();
		m_QmUpdatePhaseTimes.m_LanguageMs = Timer.ElapsedMs();
		LogPerfStage(this, "onupdate_language_changed", m_QmUpdatePhaseTimes.m_LanguageMs);
	}
	{
		CPerfTimer Timer(QmPerfEnabled());
		RefreshStreamerSkinPrivacyAfterStateChange();
		m_QmUpdatePhaseTimes.m_StreamerPrivacyMs = Timer.ElapsedMs();
		LogPerfStage(this, "onupdate_streamer_privacy", m_QmUpdatePhaseTimes.m_StreamerPrivacyMs);
	}
	// 自杀保护的自动开启计时：按墙钟推进，与渲染帧率无关。
	{
		CPerfTimer Timer(QmPerfEnabled());
		UpdateQmSelfKillProtection();
		m_QmUpdatePhaseTimes.m_SelfKillProtectionMs = Timer.ElapsedMs();
		LogPerfStage(this, "onupdate_selfkill_protection", m_QmUpdatePhaseTimes.m_SelfKillProtectionMs);
	}

	{
		CPerfTimer Timer(QmPerfEnabled());
		CUIElementBase::Init(Ui()); // update static pointer because game and editor use separate UI
		m_QmUpdatePhaseTimes.m_UiElementBaseMs = Timer.ElapsedMs();
		LogPerfStage(this, "onupdate_ui_element_base", m_QmUpdatePhaseTimes.m_UiElementBaseMs);
	}

	// handle mouse movement
	float x = 0.0f, y = 0.0f;
	IInput::ECursorType CursorType = Input()->CursorRelative(&x, &y);
	if(CursorType != IInput::CURSOR_NONE)
	{
		for(auto &pComponent : m_vpInput)
		{
			if(pComponent->OnCursorMove(x, y, CursorType))
				break;
		}
	}

	// handle touch events
	std::vector<IInput::CTouchFingerState> vTouchFingerStates = Input()->TouchFingerStates();
	for(auto &pComponent : m_vpInput)
	{
		if(pComponent->OnTouchState(vTouchFingerStates))
		{
			Input()->ClearTouchDeltas();
		}
	}

	// handle key presses
	std::fill(std::begin(m_Controls.m_aMouseOnAction), std::end(m_Controls.m_aMouseOnAction), false);
	{
		CPerfTimer Timer(QmPerfEnabled());
		Input()->ConsumeEvents([&](const IInput::CEvent &Event) {
			const bool HadCountingFocus = m_InputOverlay.HasCountingFocus();
			OnInput(Event);
			// 打开或关闭聊天、菜单的按键不属于游戏操作，但仍要同步按下状态。
			m_InputOverlay.ObservePhysicalInput(Event, HadCountingFocus);
		});
		m_QmUpdatePhaseTimes.m_InputEventsMs = Timer.ElapsedMs();
		LogPerfStage(this, "onupdate_input_events", m_QmUpdatePhaseTimes.m_InputEventsMs);
	}

	if(g_Config.m_ClSubTickAiming)
	{
		// 主号和 dummy 各自记录：同帧内切换 cl_dummy 不会把另一只的瞄准位置写错。
		for(int Dummy = 0; Dummy < NUM_DUMMIES; Dummy++)
		{
			if(m_Controls.m_aMouseOnAction[Dummy])
				m_Controls.m_aMousePosOnAction[Dummy] = m_Controls.m_aMousePos[Dummy];
		}
	}

	const char *apTopComponentNames[3] = {};
	double aTopComponentMs[3] = {};
	{
		CPerfTimer Timer(QmPerfEnabled());
		if(g_Config.m_QmPerfEnabled)
		{
			m_QmStutterCapture.PrepareComponents(m_vpAll.size());
			for(size_t i = 0; i < m_vpAll.size(); ++i)
			{
				CPerfTimer ComponentTimer;
				m_vpAll[i]->OnUpdate();
				const double ComponentMs = ComponentTimer.ElapsedMs();
				m_QmStutterCapture.RecordUpdate(i, ComponentMs);
				const char *pComponentName = i < m_vpAllPerfNames.size() ? m_vpAllPerfNames[i] : "unknown";
				for(int Slot = 0; Slot < 3; ++Slot)
				{
					if(ComponentMs <= aTopComponentMs[Slot])
						continue;
					for(int Shift = 2; Shift > Slot; --Shift)
					{
						aTopComponentMs[Shift] = aTopComponentMs[Shift - 1];
						apTopComponentNames[Shift] = apTopComponentNames[Shift - 1];
					}
					aTopComponentMs[Slot] = ComponentMs;
					apTopComponentNames[Slot] = pComponentName;
					break;
				}
				if(ComponentMs >= 4.0)
				{
					char aPayload[256];
					str_format(aPayload, sizeof(aPayload), "event=slow_update_component duration_ms=%.3f component=%s", ComponentMs, i < m_vpAllPerfNames.size() ? m_vpAllPerfNames[i] : "unknown");
					QmPerfLogPayload("perf/gameclient", aPayload, Client());
				}
			}
		}
		else
		{
			for(auto &pComponent : m_vpAll)
				pComponent->OnUpdate();
		}
		m_QmUpdatePhaseTimes.m_ComponentsTotalMs = Timer.ElapsedMs();
		LogPerfStage(this, "onupdate_components_total", m_QmUpdatePhaseTimes.m_ComponentsTotalMs);
	}

	// 皮肤组件的 OnUpdate 已处理卸载/加载通知，绘制前再修复失效句柄。
	{
		CPerfTimer Timer(QmPerfEnabled());
		RepairStaleTeeRenderInfos();
		m_QmUpdatePhaseTimes.m_RepairTeeMs = Timer.ElapsedMs();
		LogPerfStage(this, "onupdate_repair_tee_infos", m_QmUpdatePhaseTimes.m_RepairTeeMs);
	}

	{
		CPerfTimer Timer(QmPerfEnabled());
		RefreshPredictionAfterConfigChange();
		m_QmUpdatePhaseTimes.m_PredictionRefreshMs = Timer.ElapsedMs();
		LogPerfStage(this, "onupdate_prediction_refresh", m_QmUpdatePhaseTimes.m_PredictionRefreshMs);
	}

	RecordDemoHudState(false);
	RecordDemoInputState(false);
	RecordDemoGamepadState(false);
	RecordDemoInputWheelEvent();

	const double TotalMs = UpdateTimer.ElapsedMs();
	if(QmPerfEnabled() && TotalMs >= 8.0)
	{
		char aPayload[1024];
		str_format(aPayload, sizeof(aPayload),
			"event=gameclient_update_spike_detail total_ms=%.3f local_server_ms=%.3f sync_font_ms=%.3f prewarm_icons_ms=%.3f entities_prewarm_ms=%.3f skins_prepare_ms=%.3f language_ms=%.3f streamer_privacy_ms=%.3f selfkill_ms=%.3f ui_base_ms=%.3f input_ms=%.3f components_ms=%.3f repair_tee_ms=%.3f prediction_ms=%.3f top1_ms=%.3f top1_name=%s top2_ms=%.3f top2_name=%s top3_ms=%.3f top3_name=%s state=%d",
			TotalMs,
			m_QmUpdatePhaseTimes.m_LocalServerMs,
			m_QmUpdatePhaseTimes.m_SyncFontMs,
			m_QmUpdatePhaseTimes.m_PrewarmIconsMs,
			m_QmUpdatePhaseTimes.m_EntitiesPrewarmMs,
			m_QmUpdatePhaseTimes.m_SkinsPrepareMs,
			m_QmUpdatePhaseTimes.m_LanguageMs,
			m_QmUpdatePhaseTimes.m_StreamerPrivacyMs,
			m_QmUpdatePhaseTimes.m_SelfKillProtectionMs,
			m_QmUpdatePhaseTimes.m_UiElementBaseMs,
			m_QmUpdatePhaseTimes.m_InputEventsMs,
			m_QmUpdatePhaseTimes.m_ComponentsTotalMs,
			m_QmUpdatePhaseTimes.m_RepairTeeMs,
			m_QmUpdatePhaseTimes.m_PredictionRefreshMs,
			aTopComponentMs[0],
			apTopComponentNames[0] != nullptr ? apTopComponentNames[0] : "none",
			aTopComponentMs[1],
			apTopComponentNames[1] != nullptr ? apTopComponentNames[1] : "none",
			aTopComponentMs[2],
			apTopComponentNames[2] != nullptr ? apTopComponentNames[2] : "none",
			Client()->State());
		QmPerfLogPayloadForce("perf/gameclient", aPayload, Client());
	}

	if(QmPerfEnabled())
	{
		const double aPhaseMs[] = {
			m_QmUpdatePhaseTimes.m_LocalServerMs,
			m_QmUpdatePhaseTimes.m_SyncFontMs,
			m_QmUpdatePhaseTimes.m_PrewarmIconsMs,
			m_QmUpdatePhaseTimes.m_EntitiesPrewarmMs,
			m_QmUpdatePhaseTimes.m_SkinsPrepareMs,
			m_QmUpdatePhaseTimes.m_LanguageMs,
			m_QmUpdatePhaseTimes.m_StreamerPrivacyMs,
			m_QmUpdatePhaseTimes.m_SelfKillProtectionMs,
			m_QmUpdatePhaseTimes.m_UiElementBaseMs,
			m_QmUpdatePhaseTimes.m_InputEventsMs,
			m_QmUpdatePhaseTimes.m_ComponentsTotalMs,
			m_QmUpdatePhaseTimes.m_RepairTeeMs,
			m_QmUpdatePhaseTimes.m_PredictionRefreshMs,
		};
		double AccountedMs = 0.0;
		for(const double PhaseMs : aPhaseMs)
			AccountedMs += PhaseMs;
		const double UnaccountedMs = maximum(0.0, TotalMs - AccountedMs);
		SQmUpdatePhaseSummary &Summary = m_QmUpdatePhaseSummary;
		if(Summary.m_Start == 0)
			Summary.m_Start = time_get();
		++Summary.m_Samples;
		Summary.m_TotalMs += TotalMs;
		Summary.m_SumUnaccountedMs += UnaccountedMs;
		Summary.m_MaxTotalMs = maximum(Summary.m_MaxTotalMs, TotalMs);
		Summary.m_MaxUnaccountedMs = maximum(Summary.m_MaxUnaccountedMs, UnaccountedMs);
		for(size_t Index = 0; Index < std::size(aPhaseMs); ++Index)
			Summary.m_aSumMs[Index] += aPhaseMs[Index];
		if(time_get() - Summary.m_Start >= time_freq())
		{
			const double Samples = maximum(1, Summary.m_Samples);
			char aPayload[1024];
			str_format(aPayload, sizeof(aPayload),
				"event=gameclient_update_phase_summary samples=%d avg_total_ms=%.3f max_total_ms=%.3f avg_unaccounted_ms=%.3f max_unaccounted_ms=%.3f avg_local_server_ms=%.3f avg_sync_font_ms=%.3f avg_prewarm_icons_ms=%.3f avg_entities_prewarm_ms=%.3f avg_skins_prepare_ms=%.3f avg_language_ms=%.3f avg_streamer_privacy_ms=%.3f avg_selfkill_ms=%.3f avg_ui_base_ms=%.3f avg_input_ms=%.3f avg_components_ms=%.3f avg_repair_tee_ms=%.3f avg_prediction_ms=%.3f state=%d",
				Summary.m_Samples,
				Summary.m_TotalMs / Samples,
				Summary.m_MaxTotalMs,
				Summary.m_SumUnaccountedMs / Samples,
				Summary.m_MaxUnaccountedMs,
				Summary.m_aSumMs[0] / Samples,
				Summary.m_aSumMs[1] / Samples,
				Summary.m_aSumMs[2] / Samples,
				Summary.m_aSumMs[3] / Samples,
				Summary.m_aSumMs[4] / Samples,
				Summary.m_aSumMs[5] / Samples,
				Summary.m_aSumMs[6] / Samples,
				Summary.m_aSumMs[7] / Samples,
				Summary.m_aSumMs[8] / Samples,
				Summary.m_aSumMs[9] / Samples,
				Summary.m_aSumMs[10] / Samples,
				Summary.m_aSumMs[11] / Samples,
				Summary.m_aSumMs[12] / Samples,
				Client()->State());
			QmPerfLogPayloadForce("perf/gameclient", aPayload, Client());
			Summary = {};
		}
	}
}

void CGameClient::PrewarmQmIconGlyphs(int MaxGlyphs, int64_t BudgetTicks)
{
	if(MaxGlyphs <= 0 || BudgetTicks <= 0)
		return;
	const float ScreenHeight = Ui()->Screen()->h;
	if(ScreenHeight <= 0.0f || Graphics()->ScreenHeight() <= 0)
		return;
	m_QmIconPrewarm.Configure(Graphics()->ScreenHeight() / ScreenHeight, g_Config.m_QmUiIconWeight);
	if(m_QmIconPrewarm.Complete())
		return;
	const CUiScopedTextRenderState TextState(*TextRender());
	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	const bool Worker = TextRender()->QmGlyphWorkerEnabled();
	const int64_t Start = time_get();
	int Count = 0;
	int Codepoint, PixelSize;
	while(Count < MaxGlyphs && m_QmIconPrewarm.Peek(Codepoint, PixelSize))
	{
		if(Worker)
		{
			// 只有后台队列满（REJECTED）才保留游标；RETRY/UNSUPPORTED 必须
			// 推进，否则单个失败字形会永久卡住后续所有图标字号。RETRY 的
			// 字形交给可见绘制同步兜底，不会留下空白。
			if(!QmGlyphQueueResultShouldAdvance(TextRender()->QmQueueGlyphForPrewarm(Codepoint, PixelSize)))
				break;
		}
		else
		{
			TextRender()->QmPrewarmGlyph(Codepoint, PixelSize);
		}
		m_QmIconPrewarm.Advance();
		++Count;
		if(time_get() - Start >= BudgetTicks)
			break;
	}
}

void CGameClient::SyncQmUiIconWeight()
{
	const int Weight = NormalizeQmIconWeight(g_Config.m_QmUiIconWeight);
	if(m_AppliedQmUiIconWeight == Weight)
		return;

	m_AppliedQmUiIconWeight = Weight;
	TextRender()->SetIconFontWeight(Weight);
	OnWindowResize();
}

void CGameClient::SyncQmCustomFontWeight()
{
	// 只做安全网钳制：真实生效范围由渲染层按所选字体的 wght 轴范围钳制。
	const int Weight = std::clamp(g_Config.m_QmCustomFontWeight, 1, 1000);
	if(m_AppliedQmCustomFontWeight == Weight)
		return;
	m_AppliedQmCustomFontWeight = Weight;
	TextRender()->SetCustomFontWeight(Weight);
	OnWindowResize();
}

void CGameClient::RefreshStreamerSkinPrivacyAfterStateChange()
{
	const uint64_t FriendsRevision = Friends() != nullptr ? Friends()->Revision() : 0;
	if(m_LastStreamerHideSkins == g_Config.m_QmStreamerHideSkins &&
		m_LastWarListBlockEnemies == g_Config.m_QmWarListBlockEnemies &&
		(!g_Config.m_QmWarListBlockEnemies || m_LastWarListPrivacyRevision == m_WarList.Revision()) &&
		m_LastStreamerFriendsIgnoreClan == g_Config.m_ClFriendsIgnoreClan &&
		m_aLastStreamerLocalIds[0] == m_aLocalIds[0] &&
		m_aLastStreamerLocalIds[1] == m_aLocalIds[1] &&
		m_LastStreamerFriendsRevision == FriendsRevision)
		return;
	m_LastStreamerHideSkins = g_Config.m_QmStreamerHideSkins;
	m_LastWarListBlockEnemies = g_Config.m_QmWarListBlockEnemies;
	m_LastWarListPrivacyRevision = m_WarList.Revision();
	m_LastStreamerFriendsIgnoreClan = g_Config.m_ClFriendsIgnoreClan;
	std::copy(std::begin(m_aLocalIds), std::end(m_aLocalIds), std::begin(m_aLastStreamerLocalIds));
	m_LastStreamerFriendsRevision = FriendsRevision;
	for(CClientData &ClientData : m_aClients)
	{
		if(!ClientData.m_Active)
			continue;
		ClientData.m_Friend = !IsLocalClientId(ClientData.m_ClientId) && Friends() != nullptr && Friends()->IsFriend(ClientData.m_aName, ClientData.m_aClan, true);
		if(ClientData.m_pSkinInfo != nullptr)
			ClientData.UpdateRenderInfo();
	}
}

int CGameClient::RenderThrottleRefreshRate() const
{
	// 空闲刷新率只用于菜单；游戏场景在关闭垂直同步且未配置 gfx_refresh_rate
	// 时必须保持真正的无限制渲染。
	if(!m_Menus.IsActive())
		return 0;
	return m_Menus.IdleRenderFrameRate();
}

void CGameClient::RequestPredictionRefreshAfterConfigChange()
{
	m_RequestPredictionRefreshAfterConfigChange = true;
}

void CGameClient::RefreshPredictionAfterConfigChange()
{
	if(!m_RequestPredictionRefreshAfterConfigChange)
		return;

	m_RequestPredictionRefreshAfterConfigChange = false;

	if(Client()->State() != IClient::STATE_ONLINE)
		return;

	if(m_Snap.m_LocalClientId < 0 || !m_Snap.m_pLocalCharacter)
		return;

	const int Dummy = g_Config.m_ClDummy;
	const int PredTick = Client()->PredGameTick(Dummy);
	const int CurGameTick = Client()->GameTick(Dummy);
	const int MaxLatencyTicks = Client()->GameTickSpeed() + round_to_int(Client()->PredictionMarginMs() * Client()->GameTickSpeed() / 1000.0f);
	if(PredTick <= CurGameTick || PredTick >= CurGameTick + MaxLatencyTicks)
		return;

	OnPredict();
}

int CGameClient::PackDemoHudState(int DummyResetOnSwitch, int DeepflyMode, bool DummyControl, bool DummyCopyMoves)
{
	const int ClampedDummyResetOnSwitch = std::clamp(DummyResetOnSwitch, 0, 3);
	const int ClampedDeepflyMode = std::clamp(DeepflyMode, 0, 3);
	return ClampedDummyResetOnSwitch |
	       (ClampedDeepflyMode << 2) |
	       ((DummyControl ? 1 : 0) << 4) |
	       ((DummyCopyMoves ? 1 : 0) << 5);
}

void CGameClient::UnpackDemoHudState(int PackedState)
{
	m_DemoHudPlaybackState.m_Valid = true;
	m_DemoHudPlaybackState.m_DummyResetOnSwitch = PackedState & 0x3;
	m_DemoHudPlaybackState.m_DeepflyMode = (PackedState >> 2) & 0x3;
	m_DemoHudPlaybackState.m_DummyControl = ((PackedState >> 4) & 0x1) != 0;
	m_DemoHudPlaybackState.m_DummyCopyMoves = ((PackedState >> 5) & 0x1) != 0;
}

void CGameClient::RecordDemoHudState(bool Force)
{
	bool ActiveRecording = Force;
	for(int i = 0; i < RECORDER_MAX && !ActiveRecording; ++i)
	{
		ActiveRecording = DemoRecorder(i)->IsRecording();
	}
	if(!ActiveRecording || Client()->State() != IClient::STATE_ONLINE)
		return;

	const int Tick = Client()->GameTick(g_Config.m_ClDummy);
	if(!Force && Tick == m_LastDemoHudRecordTick)
		return;
	m_LastDemoHudRecordTick = Tick;

	CMsgPacker Msg(NETMSG_QM_DEMO_HUD_STATE, false);
	Msg.AddInt(PackDemoHudState(g_Config.m_ClDummyResetOnSwitch, g_Config.m_QmDeepflyMode, g_Config.m_ClDummyControl != 0, g_Config.m_ClDummyCopyMoves != 0));
	Client()->SendMsgActive(&Msg, MSGFLAG_RECORD | MSGFLAG_NOSEND);
}

void CGameClient::RecordDemoInputState(bool Force)
{
	bool ActiveRecording = Force;
	for(int i = 0; i < RECORDER_MAX && !ActiveRecording; ++i)
	{
		ActiveRecording = DemoRecorder(i)->IsRecording();
	}
	if(!ActiveRecording || Client()->State() != IClient::STATE_ONLINE)
		return;

	const int Tick = Client()->GameTick(g_Config.m_ClDummy);
	if(!Force && Tick == m_LastDemoInputRecordTick)
		return;
	m_LastDemoInputRecordTick = Tick;

	unsigned char aKeyStates[DEMO_INPUT_KEY_STATE_SIZE];
	mem_zero(aKeyStates, sizeof(aKeyStates));
	for(int Key = KEY_FIRST; Key < KEY_LAST; ++Key)
	{
		SetDemoInputKeyState(aKeyStates, Key, Input()->KeyIsPressed(Key));
	}
	for(int MouseButton = 1; MouseButton <= NUM_MOUSE_BUTTONS; ++MouseButton)
	{
		SetDemoInputKeyState(aKeyStates, KEY_MOUSE_1 + MouseButton - 1, Input()->NativeMousePressed(MouseButton));
	}

	const vec2 AimPos = m_Controls.m_aMousePos[g_Config.m_ClDummy];
	CMsgPacker Msg(NETMSG_QM_DEMO_INPUT_STATE, false);
	Msg.AddRaw(aKeyStates, sizeof(aKeyStates));
	Msg.AddInt(round_truncate(AimPos.x));
	Msg.AddInt(round_truncate(AimPos.y));
	Client()->SendMsgActive(&Msg, MSGFLAG_RECORD | MSGFLAG_NOSEND);
}

void CGameClient::RecordDemoGamepadState(bool Force)
{
	bool ActiveRecording = Force;
	for(int i = 0; i < RECORDER_MAX && !ActiveRecording; ++i)
		ActiveRecording = DemoRecorder(i)->IsRecording();
	if(!ActiveRecording || Client()->State() != IClient::STATE_ONLINE)
		return;

	const int Tick = Client()->GameTick(g_Config.m_ClDummy);
	if(!Force && Tick == m_LastDemoGamepadRecordTick)
		return;
	m_LastDemoGamepadRecordTick = Tick;

	IInput::IJoystick *pJoystick = Input()->GetActiveJoystick();
	const bool Valid = pJoystick != nullptr;
	uint32_t Buttons = 0;
	float aAxes[6] = {};
	int PlayerIndex = 0;
	if(Valid)
	{
		for(int Button = 0; Button < NUM_JOYSTICK_BUTTONS; ++Button)
			if(Input()->KeyIsPressed(KEY_JOYSTICK_BUTTON_0 + Button))
				Buttons |= 1U << Button;
		for(int Axis = 0; Axis < 6 && Axis < pJoystick->GetNumAxes(); ++Axis)
			aAxes[Axis] = std::clamp(pJoystick->GetAxisValue(Axis), -1.0f, 1.0f);
		PlayerIndex = std::clamp(pJoystick->GetIndex(), 0, 2);
	}

	CMsgPacker Msg(NETMSG_QM_DEMO_GAMEPAD_STATE, false);
	Msg.AddInt(Valid ? 1 : 0);
	Msg.AddInt(static_cast<int>(Buttons & 0xffffU));
	Msg.AddInt(static_cast<int>((Buttons >> 16) & 0xffffU));
	for(float Axis : aAxes)
		Msg.AddInt(round_to_int(Axis * 32767.0f));
	Msg.AddInt(PlayerIndex);
	Client()->SendMsgActive(&Msg, MSGFLAG_RECORD | MSGFLAG_NOSEND);
}

void CGameClient::RecordDemoInputWheelEvent() const
{
	bool ActiveRecording = false;
	for(int i = 0; i < RECORDER_MAX && !ActiveRecording; ++i)
	{
		ActiveRecording = DemoRecorder(i)->IsRecording();
	}
	if(!ActiveRecording || Client()->State() != IClient::STATE_ONLINE)
		return;

	int WheelMask = 0;
	if(Input()->KeyPress(KEY_MOUSE_WHEEL_UP))
		WheelMask |= 1 << 0;
	if(Input()->KeyPress(KEY_MOUSE_WHEEL_DOWN))
		WheelMask |= 1 << 1;
	if(Input()->KeyPress(KEY_MOUSE_WHEEL_LEFT))
		WheelMask |= 1 << 2;
	if(Input()->KeyPress(KEY_MOUSE_WHEEL_RIGHT))
		WheelMask |= 1 << 3;
	if(WheelMask == 0)
		return;

	CMsgPacker Msg(NETMSG_QM_DEMO_INPUT_WHEEL, false);
	Msg.AddInt(WheelMask);
	Client()->SendMsgActive(&Msg, MSGFLAG_RECORD | MSGFLAG_NOSEND);
}

void CGameClient::OnInput(const IInput::CEvent &Event)
{
	for(auto &pComponent : m_vpInput)
	{
		// Events with flag `FLAG_RELEASE` must always be forwarded to all components so keys being
		// released can be handled in all components also after some components have been disabled.
		if(pComponent->OnInput(Event) && (Event.m_Flags & ~IInput::FLAG_RELEASE) != 0)
			break;
	}
}

void CGameClient::OnDummySwap()
{
	const int ResetSlot = QmDummyResetSlot(g_Config.m_ClDummyResetOnSwitch, g_Config.m_ClDummy);
	if(ResetSlot >= 0)
	{
		m_Controls.ResetInput(ResetSlot);
		m_Controls.m_aInputData[ResetSlot].m_Hook = 0;
	}
	QmApplyDummySwap(m_Controls.m_aInputData[!g_Config.m_ClDummy], m_DummyInput, m_Controls.m_aInputData[g_Config.m_ClDummy]);
	m_IsDummySwapping = 1;
}

int CGameClient::OnSnapInput(int *pData, bool Dummy, bool Force)
{
	if(!Dummy)
	{
		const int Size = m_Controls.SnapInput(pData);
		return Size;
	}
	if(m_aLocalIds[!g_Config.m_ClDummy] < 0)
	{
		return 0;
	}

	if(!g_Config.m_ClDummyHammer)
	{
		m_DummyHammerResends = 0;
		if(m_DummyFire != 0)
		{
			m_DummyInput.m_Fire = QmReleasedFireState(m_HammerInput.m_Fire);
			m_DummyFire = 0;
		}

		if(!Force && (!m_DummyInput.m_Direction && !m_DummyInput.m_Jump && !m_DummyInput.m_Hook))
		{
			return 0;
		}

		mem_copy(pData, &m_DummyInput, sizeof(m_DummyInput));
		return sizeof(m_DummyInput);
	}

	const SDummyHammerSnapDecision HammerSnap = QmResolveDummyHammerSnap(m_DummyFire, m_DummyHammerResends);
	m_DummyFire = HammerSnap.m_DummyFire;
	m_DummyHammerResends = HammerSnap.m_DummyHammerResends;
	if(HammerSnap.m_Action == EDummyHammerSnapAction::NONE)
		return 0;
	if(HammerSnap.m_Action == EDummyHammerSnapAction::RESEND)
	{
		// 重复发送最新的 Fire counter，避免单个非 Vital 输入包丢失导致吞锤。
		mem_copy(pData, &m_HammerInput, sizeof(m_HammerInput));
		return sizeof(m_HammerInput);
	}

	m_HammerInput.m_Fire = QmPressedFireState(m_HammerInput.m_Fire);
	m_HammerInput.m_WantedWeapon = WEAPON_HAMMER + 1;
	if(!g_Config.m_ClDummyRestoreWeapon)
		m_DummyInput.m_WantedWeapon = WEAPON_HAMMER + 1;

	const vec2 Dir = m_LocalCharacterPos - m_aClients[m_aLocalIds[!g_Config.m_ClDummy]].m_Predicted.m_Pos;
	m_HammerInput.m_TargetX = (int)Dir.x;
	m_HammerInput.m_TargetY = (int)Dir.y;

	mem_copy(pData, &m_HammerInput, sizeof(m_HammerInput));
	return sizeof(m_HammerInput);
}

bool CGameClient::GetDummyFastInput(CNetObj_PlayerInput &DummyFastInput, const CNetObj_PlayerInput *pDummyInputData, const CCharacter *pDummyChar, int LocalTee, int DummyTee) const
{
	if(!PredictDummy() || !pDummyChar)
		return false;

	if(g_Config.m_ClDummyHammer)
	{
		DummyFastInput = m_HammerInput;
		return true;
	}

	if(g_Config.m_ClDummyCopyMoves)
	{
		DummyFastInput = m_Controls.m_aFastInput[LocalTee];
		DummyFastInput.m_Fire = m_Controls.m_aFastInput[DummyTee].m_Fire;
		DummyFastInput.m_WantedWeapon = m_Controls.m_aFastInput[DummyTee].m_WantedWeapon;
		DummyFastInput.m_NextWeapon = m_Controls.m_aFastInput[DummyTee].m_NextWeapon;
		DummyFastInput.m_PrevWeapon = m_Controls.m_aFastInput[DummyTee].m_PrevWeapon;
		if(g_Config.m_ClDummyControl)
		{
			const CNetObj_PlayerInput BaseDummyInput = pDummyInputData ? *pDummyInputData : CNetObj_PlayerInput{};
			DummyFastInput.m_Jump = BaseDummyInput.m_Jump;
			DummyFastInput.m_Fire = BaseDummyInput.m_Fire;
			DummyFastInput.m_Hook = BaseDummyInput.m_Hook;
		}
		return true;
	}

	if(g_Config.m_ClDummyControl)
	{
		const CNetObj_PlayerInput BaseDummyInput = pDummyInputData ? *pDummyInputData : CNetObj_PlayerInput{};
		DummyFastInput = BaseDummyInput;
		DummyFastInput.m_Direction = m_Controls.m_aFastInput[DummyTee].m_Direction;
		DummyFastInput.m_PlayerFlags = m_Controls.m_aFastInput[DummyTee].m_PlayerFlags;
		DummyFastInput.m_TargetX = m_Controls.m_aFastInput[DummyTee].m_TargetX;
		DummyFastInput.m_TargetY = m_Controls.m_aFastInput[DummyTee].m_TargetY;
		DummyFastInput.m_WantedWeapon = m_Controls.m_aFastInput[DummyTee].m_WantedWeapon;
		DummyFastInput.m_NextWeapon = m_Controls.m_aFastInput[DummyTee].m_NextWeapon;
		DummyFastInput.m_PrevWeapon = m_Controls.m_aFastInput[DummyTee].m_PrevWeapon;
		return true;
	}

	return false;
}

void CGameClient::OnMapLoadStart()
{
	if(m_ConnectionResourcePreparation.Pending())
		dbg_msg("client/map", "canceled pending resource preparation for '%s'", Client()->GetCurrentMap());
	// 取消旧任务并先释放借用地图数据的渲染资源，再让引擎替换地图文件。
	CancelConnectionResourcePreparation();
	m_MapLayersBackground.UnloadMap();
	m_MapLayersForeground.UnloadMap();
	m_QmSpeedupReverseHint.ClearMap();
	Collision()->Unload();
	Layers()->Unload();
}

void CGameClient::OnConnected()
{
	const bool PerfEnabled = QmPerfEnabled();
	CPerfTimer ConnectTimer(PerfEnabled);
	CPerfTimer StageTimer(PerfEnabled);
	const auto LogConnectStage = [&](const char *pStage) {
		if(!PerfEnabled)
			return;
		// 冷启动阶段独立保留，避免普通明细限流再次掩盖进服长帧的具体来源。
		QmPerfLogStage("perf/connect", pStage, StageTimer.ElapsedMs(), true, Client());
		StageTimer.Reset();
	};

	CancelConnectionResourcePreparation();
	m_FastPractice.InvalidateBufferedInputState();
	const char *pConnectCaption = DemoPlayer()->IsPlaying() ? Localize("Preparing demo playback") : Localize("Connected");
	const char *pLoadMapContent = Localize("Initializing map logic");
	// render loading before skip is calculated
	m_Menus.RenderLoading(pConnectCaption, pLoadMapContent, 0);
	// 直连或命令行走廊没有经过服务器浏览器时，这里按当前已知游戏信息补一次
	// 实体纹理预热；OnMapLoad 不再取消它，资源准备帧可以继续复用。
	m_MapImages.PrewarmEntities();
	LogConnectStage("loading_screen");
	const bool Live = Client()->State() == IClient::STATE_LOADING;
	const auto PrepareMapLogic = [&] {
		m_Layers.Init(Kernel()->RequestInterface<IMap>(), false, true, Live);
		if(Live)
			m_DesignTileSkips = m_Layers.PrepareDesignTileSkips();
		LogConnectStage("layers_init");
		m_Collision.Init(Layers());
		LogConnectStage("collision_init");
		m_GameWorld.m_Core.InitSwitchers(m_Collision.m_HighestSwitchNumber);
	};
	if(!m_ConnectionResourcePreparation.TryPrepare(PrepareMapLogic, Live))
		return;
	m_GameWorld.m_PredictedEvents.clear();
	m_RaceHelper.Init(this);
	LogConnectStage("world_and_race_init");

	// render loading before going through all components
	m_Menus.RenderLoading(pConnectCaption, pLoadMapContent, 0);
	LogConnectStage("components_loading_screen");
	for(size_t ComponentIndex = 0; ComponentIndex < m_vpAll.size(); ++ComponentIndex)
	{
		auto *pComponent = m_vpAll[ComponentIndex];
		// 逆向提示读取本图调参，等地图设置载入后再求解。
		if(pComponent == &m_QmSpeedupReverseHint)
			continue;
		CPerfTimer MapLoadTimer(QmPerfEnabled());
		const bool PrepareLiveGraphics = Live &&
						 (pComponent == &m_MapImages || pComponent == &m_MapLayersBackground || pComponent == &m_MapLayersForeground);
		if(!m_ConnectionResourcePreparation.TryPrepare([&] { pComponent->OnMapLoad(); }, PrepareLiveGraphics))
			return;
		pComponent->OnReset();
		if(QmPerfEnabled())
		{
			char aPayload[128];
			str_format(aPayload, sizeof(aPayload), "stage=component_map_load module=%s duration_ms=%.3f", m_vpAllPerfNames[ComponentIndex], MapLoadTimer.ElapsedMs());
			QmPerfLogPayloadForce("perf/connect", aPayload, Client());
		}
	}
	m_UI.OnReset();

	LogConnectStage("components_map_load_total");
	ConfigManager()->ResetGameSettings();
	LoadMapSettings();
	m_QmSpeedupReverseHint.OnMapLoad();
	LogConnectStage("map_settings");

	// 新一局开始：自杀保护回到配置默认状态，自动开启延迟重新计时。
	ResetQmSelfKillProtectionRound(true);

	if(Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		m_ConnectionResourcePreparation.Begin();
	}
	if(PerfEnabled)
		QmPerfLogStage("perf/connect", "connected_total", ConnectTimer.ElapsedMs(), true, Client());
}

void CGameClient::FinishConnectionResourcePreparation()
{
	Client()->SetLoadingStateDetail(IClient::LOADING_STATE_DETAIL_GETTING_READY);
	// 所有图层已完成，此处才按原顺序发送初始信息和认证；不能重复放行或放行已断开的连接。
	SendInfo(true);
	Client()->Rcon("crashmeplx");
	m_LocalServer.RconAuthIfPossible();
}

// 快照预测源准备失败后，等下一次完整预测发布再使用预测坐标。
static constexpr int PREDICTION_SNAPSHOT_UNAVAILABLE = -2;

static void DiscardPredictionWorld(CGameWorld &World)
{
	World.m_IsValidCopy = false;
	World.OnModified();
	World.Clear();
	World.m_PredictedEvents.clear();
	World.m_Core.m_vSwitchers.clear();
	World.m_GameTick = 0;
}

static void ResetPredictionSamples(CGameClient::CClientData &Client, vec2 SnapshotPos)
{
	Client.m_IsPredicted = false;
	Client.m_IsPredictedLocal = false;
	Client.m_ValidAntipingSmooth = false;
	Client.m_Uncertainty = 0.0f;
	Client.m_ImprovedPredPos = SnapshotPos;
	Client.m_PrevImprovedPredPos = SnapshotPos;
	std::fill(std::begin(Client.m_aSmoothStart), std::end(Client.m_aSmoothStart), 0);
	std::fill(std::begin(Client.m_aSmoothLen), std::end(Client.m_aSmoothLen), 0);
	std::fill(std::begin(Client.m_aPredPos), std::end(Client.m_aPredPos), SnapshotPos);
	std::fill(std::begin(Client.m_aPredTick), std::end(Client.m_aPredTick), 0);
}

void CGameClient::OnReset()
{
	// 离开对局：自杀保护回到配置默认值，本局自动开启的拦截不会漏到下一局。
	ResetQmSelfKillProtectionRound(false);
	CancelConnectionResourcePreparation();
	InvalidateSnapshot();
	ResetDemoPlaybackState();
	m_LastDemoHudRecordTick = -1;
	m_LastDemoInputRecordTick = -1;
	m_LastDemoGamepadRecordTick = -1;
	m_LastDemoPlaybackStateTick = -1;

	m_EditorMovementDelay = 5;

	m_PredictedTick = -1;
	std::fill(std::begin(m_aLastNewPredictedTick), std::end(m_aLastNewPredictedTick), -1);
	std::fill(std::begin(m_aLastPredictedAirJumpTick), std::end(m_aLastPredictedAirJumpTick), -1);
	std::fill(std::begin(m_aLastHammerSkinSwapHitTick), std::end(m_aLastHammerSkinSwapHitTick), -1);
	std::fill(std::begin(m_aLastRandomEmoteHammerHitTick), std::end(m_aLastRandomEmoteHammerHitTick), -1);
	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
		m_aLastRandomEmoteDamageTick[Dummy] = -1;

	m_LastRoundStartTick = -1;
	m_LastRaceTick = -1;
	m_LastFlagCarrierRed = -4;
	m_LastFlagCarrierBlue = -4;

	std::fill(std::begin(m_aCheckInfo), std::end(m_aCheckInfo), -1);

	// m_aDDNetVersionStr is initialized once in OnInit

	std::fill(std::begin(m_aLastPos), std::end(m_aLastPos), vec2(0.0f, 0.0f));
	std::fill(std::begin(m_aLastActive), std::end(m_aLastActive), false);
	ClearClientBrands();

	m_GameOver = false;
	m_GamePaused = false;

	m_SuppressEvents = false;
	m_SpawnEventsProcessed = 0;
	m_SpawnEffectsDispatched = 0;
	m_SpawnEffectsFiltered = 0;
	m_SpawnParticleAddFailures = 0;
	m_NewTick = false;
	m_NewPredictedTick = false;
	m_HammerHitTracker.Reset();
	m_PendingHammerHits.Reset();
	std::fill(std::begin(m_aConfirmedHammerHitEvent), std::end(m_aConfirmedHammerHitEvent), false);

	m_aFlagDropTick[TEAM_RED] = 0;
	m_aFlagDropTick[TEAM_BLUE] = 0;

	m_ServerMode = SERVERMODE_PURE;
	mem_zero(&m_GameInfo, sizeof(m_GameInfo));

	m_DemoSpecId = SPEC_FOLLOW;
	m_LocalCharacterPos = vec2(0.0f, 0.0f);

	m_PredictedPrevChar.Reset();
	m_PredictedChar.Reset();

	// m_Snap was cleared in InvalidateSnapshot

	std::fill(std::begin(m_aLocalTuneZone), std::end(m_aLocalTuneZone), -1);
	std::fill(std::begin(m_aReceivedTuning), std::end(m_aReceivedTuning), false);
	std::fill(std::begin(m_aExpectingTuningForZone), std::end(m_aExpectingTuningForZone), -1);
	std::fill(std::begin(m_aExpectingTuningSince), std::end(m_aExpectingTuningSince), 0);
	std::fill(std::begin(m_aTuning), std::end(m_aTuning), CTuningParams());

	m_ActiveRecordings.reset();

	for(auto &Client : m_aClients)
		Client.Reset();

	for(auto &Stats : m_aStats)
		Stats.Reset();

	std::fill(std::begin(m_aNextChangeInfo), std::end(m_aNextChangeInfo), -1);
	std::fill(std::begin(m_aLocalIds), std::end(m_aLocalIds), -1);
	m_QmDummyDistanceLink = {};
	m_DummyInput = {};
	m_HammerInput = {};
	m_DummyFire = 0;
	m_DummyHammerResends = 0;
	m_ReceivedDDNetPlayer = false;
	m_ReceivedDDNetPlayerFinishTimes = false;
	m_ReceivedDDNetPlayerFinishTimesMillis = false;

	m_Teams.Reset();
	for(auto &Teams : m_aConnectionTeams)
		Teams.Reset();
	m_GameWorld.Clear();
	m_GameWorld.m_PredictedEvents.clear();
	m_GameWorld.m_WorldConfig.m_InfiniteAmmo = true;
	if(!m_PredictedWorld.CopyWorld(&m_GameWorld))
		DiscardPredictionWorld(m_PredictedWorld);
	if(!m_PrevPredictedWorld.CopyWorld(&m_PredictedWorld))
		DiscardPredictionWorld(m_PrevPredictedWorld);
	if(!m_RegularPredictedWorld.CopyWorldClean(&m_PredictedWorld))
		DiscardPredictionWorld(m_RegularPredictedWorld);
	if(!m_PrevRegularPredictedWorld.CopyWorldClean(&m_PredictedWorld))
		DiscardPredictionWorld(m_PrevRegularPredictedWorld);
	DiscardPredictionWorld(m_ExtraPredictedWorld);
	DiscardPredictionWorld(m_PredSmoothingWorld);

	m_vSnapEntities.clear();

	std::fill(std::begin(m_aDDRaceMsgSent), std::end(m_aDDRaceMsgSent), false);
	std::fill(std::begin(m_aShowOthers), std::end(m_aShowOthers), SHOW_OTHERS_NOT_SET);
	std::fill(std::begin(m_aEnableSpectatorCount), std::end(m_aEnableSpectatorCount), -1);
	std::fill(std::begin(m_aLastUpdateTick), std::end(m_aLastUpdateTick), 0);
	std::fill(std::begin(m_aQ1menGSyncMarkUntil), std::end(m_aQ1menGSyncMarkUntil), 0);
	std::fill(std::begin(m_aQ1menGSyncFootParticlesEnabled), std::end(m_aQ1menGSyncFootParticlesEnabled), false);
	std::fill(std::begin(m_aQ1menGSyncRemoteParticlesEnabled), std::end(m_aQ1menGSyncRemoteParticlesEnabled), false);
	std::fill(std::begin(m_aQmVoiceSyncMarkUntil), std::end(m_aQmVoiceSyncMarkUntil), 0);
	std::fill(std::begin(m_aQmDeveloperMarkUntil), std::end(m_aQmDeveloperMarkUntil), 0);
	std::fill(std::begin(m_aQmDeveloperRainbow), std::end(m_aQmDeveloperRainbow), false);
	mem_zero(m_aaQmDeveloperMarkName, sizeof(m_aaQmDeveloperMarkName));

	m_PredictedDummyId = -1;
	m_IsDummySwapping = false;
	std::fill(std::begin(m_aLastProcessedEventTick), std::end(m_aLastProcessedEventTick), -1);
	m_CharOrder.Reset();
	std::fill(std::begin(m_aSwitchStateTeam), std::end(m_aSwitchStateTeam), -1);
	m_AutoTeamLock.Reset();

	m_MapBestTimeSeconds = FinishTime::UNSET;
	m_MapBestTimeMillis = 0;
	m_aMapDescription[0] = '\0';

	// m_MapBugs and m_aTuningList are reset in LoadMapSettings

	m_LastShowDistanceZoom = 0.0f;
	m_LastZoom = 0.0f;
	m_LastScreenAspect = 0.0f;
	m_LastDeadzone = 0;
	m_LastFollowFactor = 0;
	m_LastDummyConnected = false;

	m_MultiViewPersonalZoom = 0.0f;
	m_MultiViewActivated = false;
	m_MultiViewTeam = 0;
	m_MultiView.m_Solo = false;
	m_MultiView.m_IsInit = false;
	m_MultiView.m_Teleported = false;
	m_MultiView.m_OldPos = vec2(0.0f, 0.0f);
	m_MultiView.m_OldPersonalZoom = 0;
	m_MultiView.m_SecondChance = 0.0f;
	m_MultiView.m_OldCameraDistance = 0.0f;
	std::fill(std::begin(m_MultiView.m_aLastFreeze), std::end(m_MultiView.m_aLastFreeze), 0.0f);
	std::fill(std::begin(m_MultiView.m_aVanish), std::end(m_MultiView.m_aVanish), false);

	m_CursorInfo.m_CursorOwnerId = -1;
	m_CursorInfo.m_NumSamples = 0;

	m_UiRuntimeV2.Reset();
	m_QmImeManager.Reset();
	if(m_pJellyTee)
		m_pJellyTee->Reset();

	for(auto &pComponent : m_vpAll)
		pComponent->OnReset();
	m_UI.OnReset();

	if(m_pEditor != nullptr)
	{
		m_pEditor->ResetMentions();
		m_pEditor->ResetIngameMoved();
	}

	Collision()->Unload();
	Layers()->Unload();
}

void CGameClient::UpdatePositions()
{
	// local character position
	if(m_PredictedTick != PREDICTION_SNAPSHOT_UNAVAILABLE && g_Config.m_ClPredict && Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		if(!AntiPingPlayers())
		{
			if(!m_Snap.m_pLocalCharacter || (m_Snap.m_pGameInfoObj && m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER))
			{
				// don't use predicted
			}
			else
			{
				m_LocalCharacterPos = mix(m_PredictedPrevChar.m_Pos, m_PredictedChar.m_Pos, Client()->PredIntraGameTick(g_Config.m_ClDummy));
			}
		}
		else
		{
			if(!(m_Snap.m_pGameInfoObj && m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER))
			{
				if(m_Snap.m_pLocalCharacter)
					m_LocalCharacterPos = mix(m_PredictedPrevChar.m_Pos, m_PredictedChar.m_Pos, Client()->PredIntraGameTick(g_Config.m_ClDummy));
			}
			//		else
			//			m_LocalCharacterPos = mix(m_PredictedPrevChar.m_Pos, m_PredictedChar.m_Pos, Client()->PredIntraGameTick(g_Config.m_ClDummy));
		}
	}
	else if(m_Snap.m_pLocalCharacter && m_Snap.m_pLocalPrevCharacter)
	{
		m_LocalCharacterPos = mix(
			vec2(m_Snap.m_pLocalPrevCharacter->m_X, m_Snap.m_pLocalPrevCharacter->m_Y),
			vec2(m_Snap.m_pLocalCharacter->m_X, m_Snap.m_pLocalCharacter->m_Y), Client()->IntraGameTick(g_Config.m_ClDummy));
	}

	// spectator position
	if(m_Snap.m_SpecInfo.m_Active)
	{
		if(m_MultiViewActivated)
		{
			HandleMultiView();
		}
		else if(Client()->State() == IClient::STATE_DEMOPLAYBACK && m_DemoSpecId != SPEC_FOLLOW && m_Snap.m_SpecInfo.m_SpectatorId != SPEC_FREEVIEW)
		{
			m_Snap.m_SpecInfo.m_Position = mix(
				vec2(m_Snap.m_aCharacters[m_Snap.m_SpecInfo.m_SpectatorId].m_Prev.m_X, m_Snap.m_aCharacters[m_Snap.m_SpecInfo.m_SpectatorId].m_Prev.m_Y),
				vec2(m_Snap.m_aCharacters[m_Snap.m_SpecInfo.m_SpectatorId].m_Cur.m_X, m_Snap.m_aCharacters[m_Snap.m_SpecInfo.m_SpectatorId].m_Cur.m_Y),
				Client()->IntraGameTick(g_Config.m_ClDummy));
			m_Snap.m_SpecInfo.m_UsePosition = true;
		}
		else if(m_Snap.m_pSpectatorInfo && ((Client()->State() == IClient::STATE_DEMOPLAYBACK && m_DemoSpecId == SPEC_FOLLOW) || (Client()->State() != IClient::STATE_DEMOPLAYBACK && m_Snap.m_SpecInfo.m_SpectatorId != SPEC_FREEVIEW)))
		{
			if(m_Snap.m_pPrevSpectatorInfo && m_Snap.m_pPrevSpectatorInfo->m_SpectatorId == m_Snap.m_pSpectatorInfo->m_SpectatorId)
				m_Snap.m_SpecInfo.m_Position = mix(vec2(m_Snap.m_pPrevSpectatorInfo->m_X, m_Snap.m_pPrevSpectatorInfo->m_Y),
					vec2(m_Snap.m_pSpectatorInfo->m_X, m_Snap.m_pSpectatorInfo->m_Y), Client()->IntraGameTick(g_Config.m_ClDummy));
			else
				m_Snap.m_SpecInfo.m_Position = vec2(m_Snap.m_pSpectatorInfo->m_X, m_Snap.m_pSpectatorInfo->m_Y);
			m_Snap.m_SpecInfo.m_UsePosition = true;
		}
	}

	if(!m_MultiViewActivated && m_MultiView.m_IsInit)
		ResetMultiView();

	UpdateRenderedCharacters();
}

void CGameClient::OnRender()
{
	// 地图库和结算卡共享封面缓存，菜单关闭时仍完成后台任务。
	m_MapCovers.Update(Http(), Engine(), Graphics(), Storage(), Client()->LocalTime());
	UpdateQmAxiomPrediction();
	m_HudEditor.BeginRenderFrame();
	CQmIconFrameColorClock::BeginFrame(static_cast<double>(time_get()) / static_cast<double>(time_freq()));
	// qm_blank_asset_fallback 兜底轮询：设置页直改 g_Config、控制台命令等任何来源改值后，
	// 下一帧在这里触发自定义素材热重载（-1 表示初始素材尚未加载）。
	if(m_LastBlankAssetFallback >= 0 && g_Config.m_QmBlankAssetFallback != m_LastBlankAssetFallback)
	{
		m_LastBlankAssetFallback = g_Config.m_QmBlankAssetFallback;
		ReloadCustomAssetImagery();
	}
	ProcessPendingCustomAssetImageryReload();

	const bool PerfEnabled = QmPerfEnabled();
	CPerfTimer FrameTimer(PerfEnabled);
	// 仅性能日志开启时记录逐组件渲染耗时，供 render_spike_detail 使用。
	std::vector<double> vComponentRenderMs;
	if(PerfEnabled)
		vComponentRenderMs.assign(m_vpAll.size(), 0.0);

	m_pFrameScheduler->BeginFrame(Client()->PerfFrame());
	if(m_TClient.IsPreparingUpdateForShutdown())
	{
		Graphics()->Clear(0.0f, 0.0f, 0.0f);
		Ui()->MapScreen();
		TextRender()->TextColor(TextRender()->DefaultTextColor());
		Ui()->DoLabel(Ui()->Screen(), m_TClient.UpdateShutdownMessage(), 16.0f, TEXTALIGN_MC);
		Input()->Clear();
		m_pFrameScheduler->EndFrame();
		return;
	}

	const ColorRGBA ClearColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClOverlayEntities ? g_Config.m_ClBackgroundEntitiesColor : g_Config.m_ClBackgroundColor));
	const bool BackgroundLayerActive = Ui()->BeginBackgroundLayer(ClearColor);

#if defined(CONF_PLATFORM_MACOS)
	if(g_Config.m_QmMacosGraphicsDiagnostics != 0)
	{
		// 仅在诊断开启后的首次及相关配置变化时记录，避免污染每帧日志。
		static int s_LastOverlayEntities = -1;
		static unsigned s_LastBackgroundColor = 0;
		static unsigned s_LastBackgroundEntitiesColor = 0;
		static char s_aLastBackgroundEntities[IO_MAX_PATH_LENGTH] = "";
		if(s_LastOverlayEntities != g_Config.m_ClOverlayEntities ||
			s_LastBackgroundColor != g_Config.m_ClBackgroundColor ||
			s_LastBackgroundEntitiesColor != g_Config.m_ClBackgroundEntitiesColor ||
			str_comp(s_aLastBackgroundEntities, g_Config.m_ClBackgroundEntities) != 0)
		{
			log_info("gfx/entities", "clear: overlay=%d background=%06x entities_background=%06x clear_rgb=%.3f,%.3f,%.3f entities_map='%s'", g_Config.m_ClOverlayEntities, g_Config.m_ClBackgroundColor, g_Config.m_ClBackgroundEntitiesColor, ClearColor.r, ClearColor.g, ClearColor.b, g_Config.m_ClBackgroundEntities);
			s_LastOverlayEntities = g_Config.m_ClOverlayEntities;
			s_LastBackgroundColor = g_Config.m_ClBackgroundColor;
			s_LastBackgroundEntitiesColor = g_Config.m_ClBackgroundEntitiesColor;
			str_copy(s_aLastBackgroundEntities, g_Config.m_ClBackgroundEntities, sizeof(s_aLastBackgroundEntities));
		}
	}
#endif
	if(!BackgroundLayerActive)
		Graphics()->Clear(ClearColor.r, ClearColor.g, ClearColor.b);

	// check if multi view got activated
	if(!m_MultiView.m_IsInit && m_MultiViewActivated)
	{
		int TeamId = 0;
		if(m_Snap.m_SpecInfo.m_SpectatorId >= 0)
			TeamId = m_Teams.Team(m_Snap.m_SpecInfo.m_SpectatorId);

		if(TeamId > MAX_CLIENTS || TeamId < 0)
			TeamId = 0;

		if(!InitMultiView(TeamId))
		{
			ResetMultiView();
		}
	}

	// update the local character and spectate position
	{
		CPerfTimer StageTimer(PerfEnabled);
		UpdatePositions();
		LogPerfStage(this, "update_positions", StageTimer.ElapsedMs());
	}

	// display warnings
	if(m_Menus.CanDisplayWarning())
	{
		std::optional<SWarning> Warning = Graphics()->CurrentWarning();
		if(!Warning.has_value())
		{
			Warning = Client()->CurrentWarning();
		}
		if(Warning.has_value())
		{
			const SWarning &TheWarning = Warning.value();
			m_Menus.PopupWarning(TheWarning.m_aWarningTitle[0] == '\0' ? Localize("Warning") : TheWarning.m_aWarningTitle, TheWarning.m_aWarningMsg, Localize("Ok"), TheWarning.m_AutoHide ? 10s : 0s);
		}
	}

	// update camera data prior to CControls::OnRender to allow CControls::m_aTargetPos to compensate using camera data
	{
		CPerfTimer StageTimer(PerfEnabled);
		m_Camera.UpdateCamera();
		UpdateSpectatorCursor();
		LogPerfStage(this, "camera_and_cursor", StageTimer.ElapsedMs());
	}

	{
		CPerfTimer StageTimer(PerfEnabled);
		const char *pPerfPage = m_Menus.CurrentQmUiPerfPage();
		if(pPerfPage != nullptr)
			m_UiRuntimeV2.SetPerfContext(pPerfPage, m_Menus.CurrentQmUiPerfOperation());
		else
			m_UiRuntimeV2.ClearPerfContext();
		m_UiRuntimeV2.OnRender();
		LogPerfStage(this, "ui_runtime_v2", StageTimer.ElapsedMs());
	}

	// render all systems
	CPerfTimer ComponentsTimer(PerfEnabled);
	bool BackgroundBoundaryReached = false;
	const auto ReachBackgroundBoundary = [&]() {
		if(BackgroundBoundaryReached)
			return;
		BackgroundBoundaryReached = true;
		// 菜单背景属于背景层；必须在 HUD/文字之前画完并结束离屏层。
		m_Menus.RenderBackgroundLayer();
		if(BackgroundLayerActive)
			Ui()->EndBackgroundLayer();
		Ui()->BeginBackgroundFrame();
	};
	const auto RenderComponent = [&](CComponent *pComponent) {
		if(pComponent == &m_Hud)
			ReachBackgroundBoundary();
		if(pComponent == &m_Menus)
		{
			CPerfTimer StageTimer(PerfEnabled);
			pComponent->OnRender();
			LogPerfStage(this, "component_menus", StageTimer.ElapsedMs());
		}
		else
		{
			pComponent->OnRender();
		}
	};
	if(g_Config.m_QmPerfEnabled)
	{
		m_QmStutterCapture.PrepareComponents(m_vpAll.size());
		for(size_t i = 0; i < m_vpAll.size(); ++i)
		{
			CPerfTimer ComponentTimer;
			RenderComponent(m_vpAll[i]);
			const double ComponentMs = ComponentTimer.ElapsedMs();
			vComponentRenderMs[i] = ComponentMs;
			m_QmStutterCapture.RecordRender(i, ComponentMs);
		}
	}
	else
	{
		for(auto &pComponent : m_vpAll)
			RenderComponent(pComponent);
	}
	m_UI.OnRenderTooltip();
	const double ComponentsTotalMs = ComponentsTimer.ElapsedMs();
	LogPerfStage(this, "components_total", ComponentsTotalMs);

	// clear all events/input for this frame
	{
		CPerfTimer StageTimer(PerfEnabled);
		m_QmImeManager.OnFrame();
		Input()->Clear();
		LogPerfStage(this, "input_clear_and_candidates", StageTimer.ElapsedMs());
	}

	const bool WasNewTick = m_NewTick;

	// clear new tick flags
	m_NewTick = false;
	m_NewPredictedTick = false;
	std::fill(std::begin(m_aConfirmedHammerHitEvent), std::end(m_aConfirmedHammerHitEvent), false);

	if(g_Config.m_ClDummy && !Client()->DummyConnected())
		g_Config.m_ClDummy = 0;

	LogPerfStage(this, "gameclient_onrender_total", FrameTimer.ElapsedMs());

	// QmClient: 结算本帧的 stutter 诊断窗口（组件级 on_update/on_render 采样）。
	// 该函数此前只有声明和定义、没有调用点，导致卡顿诊断
	// 开启后永远不会产生 perf/stutter 报告；这里在渲染帧末尾统一消费。
	ProcessQmStutterFrame();
	LogQmIconDiagnostics(Client());

	// 像素回归探针：只在测试进程里、由 QMCLIENT_TEST_IME_GRADIENT_PROBE 开启。
	// 每帧重绘，这样它之后的任意一次 screenshot 都能拍到。
	if(m_QmImeGradientProbeEnabled)
		QmImeGradientProbeDraw(this);

	CPerfTimer EndFrameTimer(PerfEnabled);
	m_pFrameScheduler->EndFrame();
	const double EndFrameMs = EndFrameTimer.ElapsedMs();
	if(PerfEnabled)
	{
		const double RenderTotalMs = FrameTimer.ElapsedMs();
		if(RenderTotalMs >= 8.0)
		{
			char aPayload[1536];
			str_format(aPayload, sizeof(aPayload),
				"event=render_spike_detail total_ms=%.3f components_ms=%.3f endframe_ms=%.3f state=%d editor=%d",
				RenderTotalMs, ComponentsTotalMs, EndFrameMs, Client()->State(), g_Config.m_ClEditor ? 1 : 0);
			for(size_t i = 0; i < vComponentRenderMs.size(); ++i)
			{
				if(vComponentRenderMs[i] < 1.0)
					continue;
				const char *pName = i < m_vpAllPerfNames.size() ? m_vpAllPerfNames[i] : "unknown";
				char aField[96];
				str_format(aField, sizeof(aField), " c_%s_ms=%.3f", pName, vComponentRenderMs[i]);
				str_append(aPayload, aField, sizeof(aPayload));
			}
			QmPerfLogPayloadForce("perf/gameclient", aPayload, Client());
		}
	}
	// resend player and dummy info if it was filtered by server
	if(m_aLocalIds[0] >= 0 && Client()->State() == IClient::STATE_ONLINE && !m_Menus.IsActive() && WasNewTick)
	{
		if(m_aCheckInfo[0] == 0 && !m_TClient.IsFinishRenamePending(0))
		{
			if(m_pClient->IsSixup())
			{
				if(!GotWantedSkin7(false))
					SendSkinChange7(false);
				else
					m_aCheckInfo[0] = -1;
			}
			else
			{
				if(
					str_comp(m_aClients[m_aLocalIds[0]].m_aName, Client()->PlayerName()) ||
					str_comp(m_aClients[m_aLocalIds[0]].m_aClan, g_Config.m_PlayerClan) ||
					m_aClients[m_aLocalIds[0]].m_Country != g_Config.m_PlayerCountry ||
					str_comp(m_aClients[m_aLocalIds[0]].m_aSkinName, g_Config.m_ClPlayerSkin) ||
					m_aClients[m_aLocalIds[0]].m_UseCustomColor != g_Config.m_ClPlayerUseCustomColor ||
					m_aClients[m_aLocalIds[0]].m_ColorBody != (int)g_Config.m_ClPlayerColorBody ||
					m_aClients[m_aLocalIds[0]].m_ColorFeet != (int)g_Config.m_ClPlayerColorFeet)
					SendInfo(false);
				else
					m_aCheckInfo[0] = -1;
			}
		}

		if(m_aCheckInfo[0] > 0)
		{
			m_aCheckInfo[0] -= minimum(Client()->GameTick(0) - Client()->PrevGameTick(0), m_aCheckInfo[0]);
		}

		if(m_aLocalIds[1] >= 0)
		{
			if(m_aCheckInfo[1] == 0 && !m_TClient.IsFinishRenamePending(1))
			{
				if(m_pClient->IsSixup())
				{
					if(!GotWantedSkin7(true))
						SendSkinChange7(true);
					else
						m_aCheckInfo[1] = -1;
				}
				else
				{
					if(
						str_comp(m_aClients[m_aLocalIds[1]].m_aName, Client()->DummyName()) ||
						str_comp(m_aClients[m_aLocalIds[1]].m_aClan, g_Config.m_ClDummyClan) ||
						m_aClients[m_aLocalIds[1]].m_Country != g_Config.m_ClDummyCountry ||
						str_comp(m_aClients[m_aLocalIds[1]].m_aSkinName, g_Config.m_ClDummySkin) ||
						m_aClients[m_aLocalIds[1]].m_UseCustomColor != g_Config.m_ClDummyUseCustomColor ||
						m_aClients[m_aLocalIds[1]].m_ColorBody != (int)g_Config.m_ClDummyColorBody ||
						m_aClients[m_aLocalIds[1]].m_ColorFeet != (int)g_Config.m_ClDummyColorFeet)
						SendDummyInfo(false);
					else
						m_aCheckInfo[1] = -1;
				}
			}

			if(m_aCheckInfo[1] > 0)
			{
				m_aCheckInfo[1] -= minimum(Client()->GameTick(1) - Client()->PrevGameTick(1), m_aCheckInfo[1]);
			}
		}
	}

	UpdateManagedTeeRenderInfos();
}

CQmStutterCapture::SFrame CGameClient::QmStutterFrameContext()
{
	CQmStutterCapture::SFrame Frame;
	Frame.m_Enabled = g_Config.m_QmPerfEnabled;
	Frame.m_ComponentCount = m_vpAllPerfNames.size();
	Frame.m_ppComponentNames = m_vpAllPerfNames.data();
	Frame.m_pClient = Client();
	Frame.m_pConfig = ConfigManager();
	if(Frame.m_Enabled || m_QmStutterCapture.Active())
	{
		Frame.m_Frame = Client()->PerfFrame();
		Frame.m_FrameMs = Client()->RenderFrameTime() * 1000.0;
		Frame.m_RenderLimit = Client()->PerfRenderLimit();
		Frame.m_Online = Client()->State() == IClient::STATE_ONLINE;
	}
	Frame.m_pUser = this;
	Frame.m_pfnUiContext = [](void *pUser) {
		auto &Game = *static_cast<CGameClient *>(pUser);
		CQmStutterCapture::SUiContext Context;
		Context.m_pPage = Game.m_Menus.CurrentQmUiPerfPage();
		Context.m_pOperation = Game.m_Menus.CurrentQmUiPerfOperation();
		int ConfiguredLimit = g_Config.m_GfxRefreshRate > 0 ? g_Config.m_GfxRefreshRate : 0;
		if(g_Config.m_ClRefreshRate > 0 && (ConfiguredLimit == 0 || g_Config.m_ClRefreshRate < ConfiguredLimit))
			ConfiguredLimit = g_Config.m_ClRefreshRate;
		IEngineGraphics *pGraphics = Game.Kernel()->RequestInterface<IEngineGraphics>();
		const int InactiveRefreshRate = QmResolveBackgroundRefreshRate(QmBackgroundRefreshModeFromConfig(g_Config.m_QmBackgroundRefreshMode), g_Config.m_ClRefreshRateInactive, g_Config.m_GfxScreenRefreshRate, g_Config.m_ClRefreshRate);
		Context.m_LimitCause = QmDetermineStutterLimitCause(g_Config.m_GfxVsync != 0, ConfiguredLimit,
			InactiveRefreshRate, pGraphics == nullptr || pGraphics->WindowActive() != 0, Game.m_Menus.IdleRenderFrameRate());
		return Context;
	};
	return Frame;
}

void CGameClient::ProcessQmStutterFrame()
{
	m_QmStutterCapture.ProcessFrame(QmStutterFrameContext());
}

void CGameClient::OnDummyDisconnect()
{
	// 断开时取消该连接的译文与附注，重连即使复用玩家编号也不能继承旧任务。
	m_Translate.InvalidateOutgoingConnection(IClient::CONN_DUMMY);
	m_Chat.InvalidateOutgoingConnection(IClient::CONN_DUMMY);
	TClientComponent().CancelSoloSplit();
	m_aLocalIds[1] = -1;
	m_aConnectionTeams[IClient::CONN_DUMMY].Reset();
	m_AutoTeamLock.ResetConnection(IClient::CONN_DUMMY);
	m_QmDummyDistanceLink = {};
	m_aDDRaceMsgSent[1] = false;
	m_aShowOthers[1] = SHOW_OTHERS_NOT_SET;
	m_aEnableSpectatorCount[1] = -1;
	m_aLastNewPredictedTick[1] = -1;
	m_aLastPredictedAirJumpTick[1] = -1;
	m_PredictedDummyId = -1;
	m_HammerHitTracker.Reset();
	m_PendingHammerHits.Reset();
	std::fill(std::begin(m_aConfirmedHammerHitEvent), std::end(m_aConfirmedHammerHitEvent), false);
	m_FastPractice.InvalidateBufferedInputState();
}

void CGameClient::OnDummyManualDisconnect()
{
	m_QmAxiomAutoLogin.DisableDummyReconnectForServer();
}

int CGameClient::LastRaceTick() const
{
	return m_LastRaceTick;
}

int CGameClient::CurrentRaceTime() const
{
	if(m_LastRaceTick < 0)
		return 0;
	return qm_race_timing::ElapsedSeconds(Client()->GameTick(g_Config.m_ClDummy), m_LastRaceTick, Client()->GameTickSpeed());
}

bool CGameClient::IsTeamPlay() const
{
	return m_Snap.m_pGameInfoObj &&
	       (m_Snap.m_pGameInfoObj->m_GameFlags & GAMEFLAG_TEAMS) != 0;
}

int CGameClient::MinTeamSize() const
{
	// 旧服务器只有在地图设置包含该值时才会广播。
	return m_GameInfo.m_MinTeamSize != 0 ? m_GameInfo.m_MinTeamSize : Config()->m_SvMinTeamSize;
}

int CGameClient::MaxTeamSize() const
{
	// 旧服务器只有在地图设置包含该值时才会广播。
	return m_GameInfo.m_MaxTeamSize != 0 ? m_GameInfo.m_MaxTeamSize : Config()->m_SvMaxTeamSize;
}

bool CGameClient::IsWorldPaused() const
{
	return m_Snap.m_pGameInfoObj &&
	       (m_Snap.m_pGameInfoObj->m_GameStateFlags & (GAMESTATEFLAG_GAMEOVER | GAMESTATEFLAG_PAUSED)) != 0;
}

bool CGameClient::IsDemoPlaybackPaused() const
{
	return Client()->State() == IClient::STATE_DEMOPLAYBACK &&
	       DemoPlayer()->BaseInfo()->m_Paused;
}

float CGameClient::GetAnimationPlaybackSpeed() const
{
	if(IsWorldPaused() || IsDemoPlaybackPaused())
	{
		return 0.0f;
	}
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
	{
		return DemoPlayer()->BaseInfo()->m_Speed;
	}
	return 1.0f;
}

bool CGameClient::Predict() const
{
	if(m_PredictedTick == PREDICTION_SNAPSHOT_UNAVAILABLE || (!g_Config.m_ClPredict && !m_FastPractice.Enabled()))
		return false;

	if(m_Snap.m_pGameInfoObj)
	{
		if(m_Snap.m_pGameInfoObj->m_GameStateFlags & (GAMESTATEFLAG_GAMEOVER | GAMESTATEFLAG_PAUSED))
		{
			return false;
		}
	}

	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
		return false;

	return !m_Snap.m_SpecInfo.m_Active && m_Snap.m_pLocalCharacter;
}

ColorRGBA CGameClient::GetDDTeamColor(int DDTeam, float Lightness) const
{
	// TClient
	if(g_Config.m_QmOldTeamColors)
		return color_cast<ColorRGBA>(ColorHSLA(DDTeam / 64.0f, 1.0f, Lightness));

	// Use golden angle to generate unique colors with distinct adjacent colors.
	// The first DDTeam (team 1) gets angle 0°, i.e. red hue.
	const float Hue = std::fmod((DDTeam - 1) * normalized_golden_angle, 1.0f);
	return color_cast<ColorRGBA>(ColorHSLA(Hue, 1.0f, Lightness));
}

void CGameClient::FormatClientId(int ClientId, char (&aClientId)[16], EClientIdFormat Format) const
{
	if(Format == EClientIdFormat::NO_INDENT)
	{
		str_format(aClientId, sizeof(aClientId), "%d", ClientId);
	}
	else
	{
		const int HighestClientId = Format == EClientIdFormat::INDENT_AUTO ? m_Snap.m_HighestClientId : 64;
		const char *pFigureSpace = " ";
		char aNumber[8];
		str_format(aNumber, sizeof(aNumber), "%d", ClientId);
		aClientId[0] = '\0';
		if(ClientId < 100 && HighestClientId >= 100)
		{
			str_append(aClientId, pFigureSpace);
		}
		if(ClientId < 10 && HighestClientId >= 10)
		{
			str_append(aClientId, pFigureSpace);
		}
		str_append(aClientId, aNumber);
	}
	str_append(aClientId, ": ");
}

bool CGameClient::IsLocalClientId(int ClientId) const
{
	return ClientId >= 0 && (ClientId == m_aLocalIds[0] || ClientId == m_aLocalIds[1]);
}

bool CGameClient::ShouldRunSkinChangeTransition(int ClientId) const
{
	if(ClientId < 0)
		return false;
	if(!ShouldRunLiveSkinChangeTransition(Client()->State() == IClient::STATE_DEMOPLAYBACK))
		return false;

	switch(std::clamp(g_Config.m_QmSkinChangeTransitionScope, QM_SKIN_CHANGE_TRANSITION_SCOPE_OWN, QM_SKIN_CHANGE_TRANSITION_SCOPE_ALL))
	{
	case QM_SKIN_CHANGE_TRANSITION_SCOPE_OWN:
		return ClientId == m_Snap.m_LocalClientId;
	case QM_SKIN_CHANGE_TRANSITION_SCOPE_LOCAL:
		return IsLocalClientId(ClientId);
	case QM_SKIN_CHANGE_TRANSITION_SCOPE_ALL:
		return true;
	default:
		return false;
	}
}

static QmPlayerDisplayPrivacy::SDecisions ResolvePlayerDisplayPrivacy(const CGameClient &GameClient, int ClientId)
{
	const QmPlayerDisplayPrivacy::SSettings Settings{g_Config.m_QmStreamerHideNames != 0, g_Config.m_QmStreamerHideSkins != 0, g_Config.m_QmWarListBlockEnemies != 0};
	QmPlayerDisplayPrivacy::SPlayer Player;
	Player.m_ClientId = ClientId;
	if(ClientId >= 0 && ClientId < MAX_CLIENTS)
	{
		Player.m_Local = GameClient.IsLocalClientId(ClientId);
		Player.m_Friend = GameClient.m_aClients[ClientId].m_Friend;
		Player.m_Enemy = Settings.m_BlockEnemies && !Player.m_Local && GameClient.m_WarList.IsEnemy(ClientId);
	}
	return QmPlayerDisplayPrivacy::Resolve(Settings, Player);
}

bool CGameClient::ShouldBlockWarListPlayer(int ClientId) const
{
	return ResolvePlayerDisplayPrivacy(*this, ClientId).m_BlockChat;
}

bool CGameClient::ShouldHideStreamerIdentity(int ClientId) const
{
	return ResolvePlayerDisplayPrivacy(*this, ClientId).m_HideIdentity;
}

bool CGameClient::ShouldHideStreamerSkin(int ClientId) const
{
	return ResolvePlayerDisplayPrivacy(*this, ClientId).m_HideSkin;
}

void CGameClient::FormatStreamerName(int ClientId, char *pBuf, int BufSize) const
{
	if(!pBuf || BufSize <= 0)
		return;

	if(ShouldHideStreamerIdentity(ClientId))
	{
		str_format(pBuf, BufSize, "%d", ClientId);
	}
	else if(ClientId >= 0 && ClientId < MAX_CLIENTS)
	{
		str_copy(pBuf, m_aClients[ClientId].m_aName, BufSize);
	}
	else
	{
		pBuf[0] = '\0';
	}
	QmStreamerWordFilter::Filter(pBuf, g_Config.m_QmStreamerFilterWords != 0);
}

void CGameClient::RenderQmMonitoringHud()
{
	if(!g_Config.m_ClShowPerf)
		return;

	const SQmMonitoringHudLayout Layout = QmComputeMonitoringHudLayout(
		Graphics()->ScreenWidth(),
		Graphics()->ScreenHeight());
	m_QmMonitoring.RenderHud(Layout);
}

void CGameClient::FormatStreamerClan(int ClientId, char *pBuf, int BufSize) const
{
	if(!pBuf || BufSize <= 0)
		return;

	if(ShouldHideStreamerIdentity(ClientId))
	{
		pBuf[0] = '\0';
		return;
	}

	if(ClientId >= 0 && ClientId < MAX_CLIENTS)
		str_copy(pBuf, m_aClients[ClientId].m_aClan, BufSize);
	else
		pBuf[0] = '\0';
	QmStreamerWordFilter::Filter(pBuf, g_Config.m_QmStreamerFilterWords != 0);
}

namespace
{
	bool IsAsciiDigit(char c)
	{
		return c >= '0' && c <= '9';
	}

	void AppendVoteText(char *pBuf, int BufSize, int &Length, const char *pText, int TextLen)
	{
		if(!pBuf || BufSize <= 0 || Length >= BufSize - 1 || !pText || TextLen <= 0)
			return;

		const int CopyLen = minimum(TextLen, BufSize - 1 - Length);
		mem_copy(pBuf + Length, pText, CopyLen);
		Length += CopyLen;
		pBuf[Length] = '\0';
	}

	void AppendVoteText(char *pBuf, int BufSize, int &Length, const char *pText)
	{
		if(!pText)
			return;

		AppendVoteText(pBuf, BufSize, Length, pText, str_length(pText));
	}

	struct SVoteClientLabel
	{
		int m_ClientId = -1;
		const char *m_pName = nullptr;
		int m_NameLen = 0;
		int m_Consumed = 0;
	};

	bool ParseVoteClientId(const char *&pCursor, int &ClientId)
	{
		if(!IsAsciiDigit(*pCursor))
			return false;

		ClientId = 0;
		do
		{
			ClientId = ClientId * 10 + (*pCursor - '0');
			if(ClientId >= MAX_CLIENTS)
				return false;
			++pCursor;
		} while(IsAsciiDigit(*pCursor));
		return true;
	}

	bool ParseQuotedVoteClientLabel(const char *pText, SVoteClientLabel &Out)
	{
		if(!pText || *pText != '\'')
			return false;

		const char *pCursor = pText + 1;
		while(*pCursor == ' ')
			++pCursor;

		int ClientId;
		if(!ParseVoteClientId(pCursor, ClientId))
			return false;

		if(*pCursor != ':' || pCursor[1] != ' ')
			return false;

		pCursor += 2;
		const char *pQuoteEnd = str_find(pCursor, "'");
		if(!pQuoteEnd || pQuoteEnd == pCursor)
			return false;

		Out.m_ClientId = ClientId;
		Out.m_pName = pCursor;
		Out.m_NameLen = (int)(pQuoteEnd - pCursor);
		Out.m_Consumed = (int)(pQuoteEnd - pText) + 1;
		return true;
	}

	bool ParseFullVoteClientLabel(const char *pText, SVoteClientLabel &Out)
	{
		if(!pText)
			return false;

		const char *pCursor = pText;
		while(*pCursor == ' ')
			++pCursor;

		int ClientId;
		if(!ParseVoteClientId(pCursor, ClientId))
			return false;

		if(*pCursor != ':' || pCursor[1] != ' ')
			return false;

		pCursor += 2;
		if(*pCursor == '\0')
			return false;

		Out.m_ClientId = ClientId;
		Out.m_pName = pCursor;
		Out.m_NameLen = str_length(pCursor);
		Out.m_Consumed = str_length(pText);
		return true;
	}
}

void CGameClient::FormatStreamerVoteText(const char *pText, char *pBuf, int BufSize) const
{
	if(!pBuf || BufSize <= 0)
		return;

	pBuf[0] = '\0';
	if(!pText)
		return;

	if(!g_Config.m_QmStreamerHideNames && !g_Config.m_QmWarListBlockEnemies)
	{
		str_copy(pBuf, pText, BufSize);
		return;
	}

	SVoteClientLabel Label;
	if(ParseFullVoteClientLabel(pText, Label) &&
		ShouldHideStreamerIdentity(Label.m_ClientId) &&
		str_comp_num(m_aClients[Label.m_ClientId].m_aName, Label.m_pName, Label.m_NameLen) == 0 &&
		m_aClients[Label.m_ClientId].m_aName[Label.m_NameLen] == '\0')
	{
		str_format(pBuf, BufSize, "%d", Label.m_ClientId);
		return;
	}

	int Length = 0;
	for(const char *pCursor = pText; *pCursor != '\0';)
	{
		bool Replaced = false;
		SVoteClientLabel QuotedLabel;
		if(ParseQuotedVoteClientLabel(pCursor, QuotedLabel) &&
			ShouldHideStreamerIdentity(QuotedLabel.m_ClientId) &&
			str_comp_num(m_aClients[QuotedLabel.m_ClientId].m_aName, QuotedLabel.m_pName, QuotedLabel.m_NameLen) == 0 &&
			m_aClients[QuotedLabel.m_ClientId].m_aName[QuotedLabel.m_NameLen] == '\0')
		{
			char aClientId[16];
			str_format(aClientId, sizeof(aClientId), "%d", QuotedLabel.m_ClientId);
			AppendVoteText(pBuf, BufSize, Length, "'");
			AppendVoteText(pBuf, BufSize, Length, aClientId);
			AppendVoteText(pBuf, BufSize, Length, "'");
			pCursor += QuotedLabel.m_Consumed;
			Replaced = true;
		}

		if(!Replaced && *pCursor == '\'')
		{
			const char *pQuoteEnd = str_find(pCursor + 1, "'");
			if(pQuoteEnd)
			{
				const int NameLen = (int)(pQuoteEnd - (pCursor + 1));
				for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
				{
					if(!ShouldHideStreamerIdentity(ClientId))
						continue;

					const char *pClientName = m_aClients[ClientId].m_aName;
					if(str_comp_num(pClientName, pCursor + 1, NameLen) != 0 || pClientName[NameLen] != '\0')
						continue;

					char aClientId[16];
					str_format(aClientId, sizeof(aClientId), "%d", ClientId);
					AppendVoteText(pBuf, BufSize, Length, "'");
					AppendVoteText(pBuf, BufSize, Length, aClientId);
					AppendVoteText(pBuf, BufSize, Length, "'");
					pCursor = pQuoteEnd + 1;
					Replaced = true;
					break;
				}
			}
		}

		if(Replaced)
			continue;

		AppendVoteText(pBuf, BufSize, Length, pCursor, 1);
		++pCursor;
	}
}

void CGameClient::PrepareInputForSend(int *pData, int Size, bool Dummy)
{
	m_FastPractice.PrepareInputForSend(pData, Size, Dummy);
	if(qm_mobile_spectator::Enabled() && Size >= (int)sizeof(CNetObj_PlayerInput))
		qm_mobile_spectator::NeutralizeGameplayInput(*reinterpret_cast<CNetObj_PlayerInput *>(pData));
}

void CGameClient::OnRelease()
{
	// release all systems
	for(auto &pComponent : m_vpAll)
		pComponent->OnRelease();
}

void CGameClient::OnMessage(int MsgId, CUnpacker *pUnpacker, int Conn, bool Dummy)
{
	// special messages
	static_assert((int)NETMSGTYPE_SV_TUNEPARAMS == (int)protocol7::NETMSGTYPE_SV_TUNEPARAMS, "0.6 and 0.7 tune message id do not match");
	if(MsgId == NETMSGTYPE_SV_TUNEPARAMS)
	{
		// unpack the new tuning
		CTuningParams NewTuning;

		// No jetpack on DDNet incompatible servers,
		// jetpack strength will be received by tune params
		NewTuning.m_JetpackStrength = 0;

		int *pParams = NewTuning.NetworkArray();
		for(int i = 0; i < CTuningParams::Num(); i++)
		{
			static_assert(offsetof(CTuningParams, m_LaserDamage) / sizeof(CTuneParam) == 30);
			if(i == 30 && Client()->IsSixup()) // laser_damage was removed in 0.7
			{
				continue;
			}

			const int Value = pUnpacker->GetInt();

			// check for unpacking errors
			if(pUnpacker->Error())
				break;

			pParams[i] = Value;
		}

		m_ServerMode = SERVERMODE_PURE;

		m_aReceivedTuning[Conn] = true;
		// apply new tuning
		m_aTuning[Conn] = NewTuning;
		return;
	}

	void *pRawMsg = TranslateGameMsg(&MsgId, pUnpacker, Conn);

	if(!pRawMsg)
	{
		// the 0.7 version of this error message is printed on translation
		// in sixup/translate_game.cpp
		if(!Client()->IsSixup())
		{
			log_debug("client", "dropped weird message '%s' (%d), failed on '%s'",
				m_NetObjHandler.GetMsgName(MsgId), MsgId, m_NetObjHandler.FailedMsgOn());
		}
		return;
	}

	if(MsgId == NETMSGTYPE_SV_CHANGEINFOCOOLDOWN)
	{
		CNetMsg_Sv_ChangeInfoCooldown *pMsg = (CNetMsg_Sv_ChangeInfoCooldown *)pRawMsg;
		m_aNextChangeInfo[Conn] = pMsg->m_WaitUntil;
		return;
	}

	if(MsgId == NETMSGTYPE_SV_CHAT)
	{
		CNetMsg_Sv_Chat *pMsg = (CNetMsg_Sv_Chat *)pRawMsg;
		m_TClient.OnChatMessage(pMsg, Conn);
		if(pMsg->m_ClientId < 0 && pMsg->m_pMessage != nullptr)
		{
			m_TClient.HandleLocalSaveMessage(pMsg, Conn);
			m_TClient.HandleSwapCountdownMessage(pMsg->m_pMessage, Conn);
			m_Hud.HandleSpamProtectionMessage(pMsg->m_pMessage);
		}
	}

	if(MsgId == NETMSGTYPE_SV_TEAMSSTATE || MsgId == NETMSGTYPE_SV_TEAMSSTATELEGACY)
	{
		ProcessTeamsState(Conn, pUnpacker);
		m_Ghost.m_AllowRestart = true;
		m_RaceDemo.m_AllowRestart = true;
		if(Dummy)
			return;
	}

	if(Dummy)
	{
		if(MsgId == NETMSGTYPE_SV_READYTOENTER)
		{
			// reload 后分身连接也必须完成进入游戏握手。
			Client()->EnterGame(Conn);
		}
		else if(MsgId == NETMSGTYPE_SV_CHAT && m_aLocalIds[0] >= 0 && m_aLocalIds[1] >= 0)
		{
			CNetMsg_Sv_Chat *pMsg = (CNetMsg_Sv_Chat *)pRawMsg;

			if((pMsg->m_Team == 1 && (m_aClients[m_aLocalIds[0]].m_Team != m_aClients[m_aLocalIds[1]].m_Team || m_Teams.Team(m_aLocalIds[0]) != m_Teams.Team(m_aLocalIds[1]))) || pMsg->m_Team > 1)
			{
				m_Chat.OnMessage(MsgId, pRawMsg, Conn);
			}
		}
		else if(MsgId == NETMSGTYPE_SV_MODERATORALERT)
		{
			// 管理员警告可能只发给 dummy 连接，必须单独分发。
			m_ImportantAlert.OnMessage(MsgId, pRawMsg);
		}
		return; // no need of all that stuff for the dummy
	}

	// TODO: this should be done smarter
	for(auto &pComponent : m_vpAll)
		pComponent->OnMessage(MsgId, pRawMsg);

	if(MsgId == NETMSGTYPE_SV_READYTOENTER)
	{
		Client()->EnterGame(Conn);
	}
	else if(MsgId == NETMSGTYPE_SV_EMOTICON)
	{
		CNetMsg_Sv_Emoticon *pMsg = (CNetMsg_Sv_Emoticon *)pRawMsg;

		// apply
		m_aClients[pMsg->m_ClientId].m_Emoticon = pMsg->m_Emoticon;
		m_aClients[pMsg->m_ClientId].m_EmoticonStartTick = Client()->GameTick(Conn);
		m_aClients[pMsg->m_ClientId].m_EmoticonStartFraction = Client()->IntraGameTickSincePrev(Conn);
	}
	else if(MsgId == NETMSGTYPE_SV_SOUNDGLOBAL)
	{
		if(m_SuppressEvents)
			return;

		// don't enqueue pseudo-global sounds from demos (created by PlayAndRecord)
		CNetMsg_Sv_SoundGlobal *pMsg = (CNetMsg_Sv_SoundGlobal *)pRawMsg;
		if(pMsg->m_SoundId == SOUND_CTF_DROP || pMsg->m_SoundId == SOUND_CTF_RETURN ||
			pMsg->m_SoundId == SOUND_CTF_CAPTURE || pMsg->m_SoundId == SOUND_CTF_GRAB_EN ||
			pMsg->m_SoundId == SOUND_CTF_GRAB_PL)
		{
			if(g_Config.m_SndGame)
				m_Sounds.Enqueue(CSounds::CHN_GLOBAL, pMsg->m_SoundId);
		}
		else
		{
			if(g_Config.m_SndGame)
				m_Sounds.Play(CSounds::CHN_GLOBAL, pMsg->m_SoundId, 1.0f);
		}
	}
	else if(MsgId == NETMSGTYPE_SV_KILLMSG)
	{
		CNetMsg_Sv_KillMsg *pMsg = (CNetMsg_Sv_KillMsg *)pRawMsg;
		if(pMsg->m_Victim < 0 || pMsg->m_Victim >= MAX_CLIENTS)
			return;
		QmHudMarkTeeDead(m_aClients[pMsg->m_Victim].m_HudFrozenTeeState, Client()->GameTick(Conn), Client()->PredGameTick(Conn));

		// reset character prediction
		if(!(m_GameWorld.m_WorldConfig.m_IsFNG && pMsg->m_Weapon == WEAPON_LASER))
		{
			m_CharOrder.GiveWeak(pMsg->m_Victim);
			if(CCharacter *pChar = m_GameWorld.GetCharacterById(pMsg->m_Victim))
				pChar->ResetPrediction();
			m_GameWorld.ReleaseHooked(pMsg->m_Victim);
		}

		// if we are spectating a static id set (team 0) and somebody killed, and its not a guy in solo, we remove them from the list
		// never remove players from the list if it is a pvp server
		if(IsMultiViewIdSet() && m_MultiViewTeam == 0 && m_aMultiViewId[pMsg->m_Victim] && !m_aClients[pMsg->m_Victim].m_Spec && !m_MultiView.m_Solo && !m_GameInfo.m_Pvp)
		{
			m_aMultiViewId[pMsg->m_Victim] = false;

			// if everyone of a team killed, we have no ids to spectate anymore, so we disable multi view
			if(!IsMultiViewIdSet())
			{
				ResetMultiView();
			}
			else
			{
				// the "main" tee killed, search a new one
				if(m_Snap.m_SpecInfo.m_SpectatorId == pMsg->m_Victim)
				{
					int NewClientId = FindFirstMultiViewId();
					if(NewClientId < MAX_CLIENTS && NewClientId >= 0)
					{
						CleanMultiViewId(NewClientId);
						m_aMultiViewId[NewClientId] = true;
						m_Spectator.Spectate(NewClientId);
					}
				}
			}
		}
	}
	else if(MsgId == NETMSGTYPE_SV_KILLMSGTEAM)
	{
		CNetMsg_Sv_KillMsgTeam *pMsg = (CNetMsg_Sv_KillMsgTeam *)pRawMsg;
		const int GameTick = Client()->GameTick(Conn);
		const int PredictedGameTick = Client()->PredGameTick(Conn);

		// reset prediction
		std::vector<std::pair<int, int>> vStrongWeakSorted;
		for(int i = 0; i < MAX_CLIENTS; i++)
		{
			if(m_Teams.Team(i) == pMsg->m_Team)
			{
				if(m_aClients[i].m_Active)
					QmHudMarkTeeDead(m_aClients[i].m_HudFrozenTeeState, GameTick, PredictedGameTick);
				if(CCharacter *pChar = m_GameWorld.GetCharacterById(i))
				{
					pChar->ResetPrediction();
					vStrongWeakSorted.emplace_back(i, pMsg->m_First == i ? MAX_CLIENTS : (pChar ? pChar->GetStrongWeakId() : 0));
				}
				m_GameWorld.ReleaseHooked(i);
			}
		}
		std::stable_sort(vStrongWeakSorted.begin(), vStrongWeakSorted.end(), [](auto &Left, auto &Right) { return Left.second > Right.second; });
		for(auto Id : vStrongWeakSorted)
		{
			m_CharOrder.GiveWeak(Id.first);
		}
	}
	else if(MsgId == NETMSGTYPE_SV_MAPSOUNDGLOBAL)
	{
		if(m_SuppressEvents)
			return;

		if(!g_Config.m_SndGame)
			return;

		CNetMsg_Sv_MapSoundGlobal *pMsg = (CNetMsg_Sv_MapSoundGlobal *)pRawMsg;
		m_MapSounds.Play(CSounds::CHN_GLOBAL, pMsg->m_SoundId);
	}
	else if(MsgId == NETMSGTYPE_SV_PREINPUT)
	{
		CNetMsg_Sv_PreInput *pMsg = (CNetMsg_Sv_PreInput *)pRawMsg;
		if(pMsg->m_Owner >= 0 && pMsg->m_Owner < MAX_CLIENTS && pMsg->m_IntendedTick >= 0)
		{
			m_aClients[pMsg->m_Owner].m_aPreInputs[pMsg->m_IntendedTick % 200] = *pMsg;
			m_QmWaterHammerIndicator.OnPreInput(*pMsg);
		}
	}
	else if(MsgId == NETMSGTYPE_SV_SAVECODE)
	{
		const CNetMsg_Sv_SaveCode *pMsg = (CNetMsg_Sv_SaveCode *)pRawMsg;
		OnSaveCodeNetMessage(pMsg);
	}
	else if(MsgId == NETMSGTYPE_SV_RECORD || MsgId == NETMSGTYPE_SV_RECORDLEGACY)
	{
		CNetMsg_Sv_Record *pMsg = static_cast<CNetMsg_Sv_Record *>(pRawMsg);
		if(pMsg->m_ServerTimeBest > 0)
		{
			m_MapBestTimeSeconds = pMsg->m_ServerTimeBest / 100;
			m_MapBestTimeMillis = (pMsg->m_ServerTimeBest % 100) * 10;
		}
		else if(m_MapBestTimeSeconds == FinishTime::UNSET)
		{
			// some PvP mods based on DDNet accidentally send a best time of 0, despite having no finished races
		}
	}
	else if(MsgId == NETMSGTYPE_SV_MAPINFO)
	{
		CNetMsg_Sv_MapInfo *pMsg = static_cast<CNetMsg_Sv_MapInfo *>(pRawMsg);
		str_copy(m_aMapDescription, pMsg->m_pDescription);
	}
}

void CGameClient::OnClientBrandsMessage(CUnpacker *pUnpacker)
{
	const int Version = pUnpacker->GetInt();
	const int NumEntries = pUnpacker->GetInt();
	if(pUnpacker->Error() || Version != CLIENT_BRANDS_PROTOCOL_VERSION || NumEntries < 0 || NumEntries > MAX_CLIENTS)
		return;

	char aaClientBrandNames[MAX_CLIENTS][MAX_NAME_LENGTH] = {};
	EClientBrand aClientBrands[MAX_CLIENTS] = {};
	int NumValidEntries = 0;
	for(int Entry = 0; Entry < NumEntries; ++Entry)
	{
		const char *pName = pUnpacker->GetString(CUnpacker::SANITIZE_CC);
		const EClientBrand Brand = ClientBrandFromInt(pUnpacker->GetInt());
		if(pUnpacker->Error())
			return;
		if(pName[0] == '\0' || Brand == EClientBrand::NONE)
			continue;

		bool Found = false;
		for(int Existing = 0; Existing < NumValidEntries; ++Existing)
		{
			if(str_comp(aaClientBrandNames[Existing], pName) == 0)
			{
				aClientBrands[Existing] = Brand;
				Found = true;
				break;
			}
		}
		if(Found || NumValidEntries >= MAX_CLIENTS)
			continue;

		str_copy(aaClientBrandNames[NumValidEntries], pName);
		aClientBrands[NumValidEntries] = Brand;
		++NumValidEntries;
	}

	mem_copy(m_aaClientBrandNames, aaClientBrandNames, sizeof(m_aaClientBrandNames));
	mem_copy(m_aClientBrands, aClientBrands, sizeof(m_aClientBrands));
}

bool CGameClient::OnDemoPlaybackMessage(int MsgId, CUnpacker *pUnpacker)
{
	if(MsgId == NETMSG_QM_DEMO_HUD_STATE)
	{
		const int PackedState = pUnpacker->GetInt();
		if(!pUnpacker->Error())
			UnpackDemoHudState(PackedState);
		return true;
	}

	if(MsgId == NETMSG_QM_DEMO_INPUT_STATE)
	{
		const void *pKeyStates = pUnpacker->GetRaw(DEMO_INPUT_KEY_STATE_SIZE);
		const int TargetX = pUnpacker->GetInt();
		const int TargetY = pUnpacker->GetInt();
		if(pKeyStates != nullptr && !pUnpacker->Error())
		{
			mem_copy(m_DemoInputPlaybackState.m_aKeyStates, pKeyStates, sizeof(m_DemoInputPlaybackState.m_aKeyStates));
			m_DemoInputPlaybackState.m_TargetX = TargetX;
			m_DemoInputPlaybackState.m_TargetY = TargetY;
			m_DemoInputPlaybackState.m_Valid = true;
		}
		return true;
	}

	if(MsgId == NETMSG_QM_DEMO_INPUT_WHEEL)
	{
		const int WheelMask = pUnpacker->GetInt();
		if(!pUnpacker->Error())
		{
			m_DemoInputPlaybackState.m_WheelMask = WheelMask & 0xf;
			++m_DemoInputPlaybackState.m_WheelSequence;
		}
		return true;
	}

	if(MsgId == NETMSG_QM_DEMO_GAMEPAD_STATE)
	{
		const int Valid = pUnpacker->GetInt();
		const int ButtonsLow = pUnpacker->GetInt();
		const int ButtonsHigh = pUnpacker->GetInt();
		float aAxes[6];
		for(float &Axis : aAxes)
			Axis = pUnpacker->GetInt() / 32767.0f;
		const int PlayerIndex = pUnpacker->GetInt();
		if(!pUnpacker->Error())
		{
			const bool ValidGamepad = Valid != 0;
			m_DemoInputPlaybackState.m_GamepadValid = ValidGamepad;
			// Valid == 0 时归一化为全释放、轴居中、玩家 0，避免伪造或异常数据带进回放。
			m_DemoInputPlaybackState.m_GamepadButtons = ValidGamepad ? (static_cast<uint32_t>(ButtonsLow & 0xffff) | (static_cast<uint32_t>(ButtonsHigh & 0xffff) << 16)) : 0;
			for(int i = 0; i < 6; ++i)
				m_DemoInputPlaybackState.m_aGamepadAxes[i] = ValidGamepad ? std::clamp(aAxes[i], -1.0f, 1.0f) : 0.0f;
			m_DemoInputPlaybackState.m_GamepadPlayerIndex = ValidGamepad ? std::clamp(PlayerIndex, 0, 2) : 0;
			m_DemoInputPlaybackState.m_Valid = true;
		}
		return true;
	}

	return false;
}

void CGameClient::ResetDemoPlaybackState()
{
	m_DemoHudPlaybackState = {};
	m_DemoInputPlaybackState = {};
	m_HammerHitTracker.Reset();
	m_PendingHammerHits.Reset();
	for(auto &Client : m_aClients)
		Client.m_HudFrozenTeeState = {};
}

void CGameClient::OnStateChange(int NewState, int OldState)
{
	// reset everything when not already connected (to keep gathered stuff)
	if(NewState < IClient::STATE_ONLINE)
		OnReset();

	// then change the state
	for(auto &pComponent : m_vpAll)
		pComponent->OnStateChange(NewState, OldState);
}

void CGameClient::OnScreenshotTaken(CImageInfo &&Image, const char *pPath)
{
	m_UiEffects.StartScreenshotAnimation(std::move(Image), pPath);
}

IGraphics::FScreenshotProcessor CGameClient::ScreenshotProcessor()
{
	const CQmScreenshotManager::SWatermarkOptions Options = CQmScreenshotManager::CurrentWatermarkOptions();
	const int State = Client()->State();
	const char *pMapName = State == IClient::STATE_ONLINE || State == IClient::STATE_DEMOPLAYBACK ? Client()->GetCurrentMap() : "";
	return CQmScreenshotManager::CaptureProcessor(Storage(), g_Config.m_QmScreenshotWatermark != 0, Options, pMapName, std::time(nullptr));
}

void CGameClient::SetPoseCamera(vec2 Center, float Zoom)
{
	m_Camera.SetDemoView(Center, Zoom);
	// 自由视角下相机中心取自 m_aMousePos（和 demo 同一套），所以外部给定的取景
	// 必须同时写进那里，否则「适配取景」和拖动平移会被下一帧的鼠标位置覆盖。
	m_Controls.m_aMousePos[g_Config.m_ClDummy] = Center;
}

bool CGameClient::PoseSkinsReady()
{
	// 合影是合成快照，没有 demo 播放，也就没有任何"皮肤已经加载"的前置动作。
	// 这里按快照里真实用到的皮肤名驱动加载，并回报是否都已经是可绘制状态，
	// 让引擎在开拍前等它们就绪——否则社区皮肤会以 default 出现在成片里。
	// 只收集快照里真的存在的客户端：m_aClients 是定长数组，未使用的槽位也带着
	// 默认名字，把它们算进来会让闸门永远在等一批不存在的皮肤。
	std::vector<std::string> vNames;
	vNames.reserve(MAX_CLIENTS);
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		if(!m_Snap.m_aCharacters[i].m_Active)
			continue;
		const CClientData &ClientData = m_aClients[i];
		if(ClientData.m_aSkinName[0] == 0)
			continue;
		// 与 RefreshSkin 取的是同一个字段：名字一致才可能拿到同一份皮肤。
		vNames.emplace_back(ClientData.m_aSkinName);
	}
	if(vNames.empty())
		return true;
	std::string PendingName;
	if(m_Skins.PoseSkinsReady(vNames, &PendingName))
		return true;
	// 等待期间必须主动推进皮肤管线：OnUpdate 有最高 500 ms 的节流，
	// 只靠常规帧循环等待会变成空等，抓帧永远等不到 LOADED。
	m_Skins.UpdateForSettingsWarmup();
	return false;
}

bool CGameClient::QmUiAnimationsIdle() const
{
	const CUiV2AnimationRuntime *pRuntime = m_UI.QmAnimationRuntime();
	return pRuntime == nullptr || pRuntime->ActiveTrackCount() == 0;
}

void CGameClient::OnShutdown()
{
	CancelConnectionResourcePreparation();
	// 退出前结算进行中的 stutter 窗口，避免最后的诊断数据丢失
	if(m_QmStutterCapture.Active())
		m_QmStutterCapture.Finish(QmStutterFrameContext());

	for(auto &pComponent : m_vpAll)
		pComponent->OnShutdown();

	m_MapCovers.Shutdown(Graphics());
	m_UI.OnShutdown();
	m_LocalServer.KillServer();
}

void CGameClient::OnEnterGame()
{
}

void CGameClient::OnGameOver()
{
	// 本地完成计数已迁移到 CQmClient::OnMessage：DDNet 系服务端不产生
	// GAMEOVER，旧挂点在标准赛道服上永远不会触发；现在由 RaceFinish
	// 事件（0.7）与「finished in」聊天广播（0.6）检测完成。
	if(Client()->State() != IClient::STATE_DEMOPLAYBACK && g_Config.m_ClEditor == 0)
		Client()->AutoScreenshot_Start();
}

void CGameClient::OnStartGame()
{
	if(Client()->State() != IClient::STATE_DEMOPLAYBACK && !g_Config.m_ClAutoDemoOnConnect)
		Client()->DemoRecorder_HandleAutoStart();
	m_Statboard.OnReset();
}

void CGameClient::OnStartRound()
{
	// In GamePaused or GameOver state RoundStartTick is updated on each tick
	// hence no need to reset stats until player leaves GameOver
	// and it would be a mistake to reset stats after or during the pause
	m_Statboard.OnReset();

	// Restart automatic race demo recording
	m_RaceDemo.OnReset();
}

void CGameClient::OnFlagGrab(int TeamId)
{
	if(TeamId == TEAM_RED)
		m_aStats[m_Snap.m_pGameDataObj->m_FlagCarrierRed].m_FlagGrabs++;
	else
		m_aStats[m_Snap.m_pGameDataObj->m_FlagCarrierBlue].m_FlagGrabs++;
}

void CGameClient::OnWindowResize()
{
	m_QmIconPrewarm.Invalidate();
	for(auto &pComponent : m_vpAll)
		pComponent->OnWindowResize();

	Ui()->OnWindowResize();
}

void CGameClient::OnLanguageChange()
{
	// The actual language change is delayed because it
	// might require clearing the text render font atlas,
	// which would invalidate text that is currently drawn.
	m_LanguageChanged = true;
}

void CGameClient::HandleLanguageChanged()
{
	if(!m_LanguageChanged)
		return;
	if(g_Config.m_ClEditor)
		return;
	m_LanguageChanged = false;

	const bool Loaded = g_Localization.Load(g_Config.m_ClLanguagefile, Storage(), Console());
	if(!Loaded)
	{
		str_copy(g_Config.m_ClLanguagefile, gs_aLoadedLanguageFile);
		return;
	}
	str_copy(gs_aLoadedLanguageFile, g_Config.m_ClLanguagefile);

	TextRender()->SetFontLanguageVariant(g_Config.m_ClLanguagefile);
	m_Menus.InvalidateSettingsRuntimeCaches(ESettingsInvalidationReason::LANGUAGE_CHANGED);

	// Clear all text containers
	Client()->OnWindowResize();
}

void CGameClient::RenderShutdownMessage()
{
	const char *pMessage = nullptr;
	if(Client()->State() == IClient::STATE_QUITTING)
		pMessage = Localize("Quitting. Please wait…");
	else if(Client()->State() == IClient::STATE_RESTARTING)
		pMessage = Localize("Restarting. Please wait…");
	else
		dbg_assert_failed("Invalid client state for quitting message");

	// This function only gets called after the render loop has already terminated, so we have to call Swap manually.
	Graphics()->Clear(0.0f, 0.0f, 0.0f);
	Ui()->MapScreen();
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	Ui()->DoLabel(Ui()->Screen(), pMessage, 16.0f, TEXTALIGN_MC);
	Graphics()->Swap();
	Graphics()->Clear(0.0f, 0.0f, 0.0f);
}

bool CGameClient::PrepareForShutdown(bool Force)
{
	return m_TClient.PrepareForShutdown(Force);
}

void CGameClient::ProcessDemoSnapshot(CSnapshot *pSnap)
{
	for(int Index = 0; Index < pSnap->NumItems(); Index++)
	{
		const CSnapshotItem *pItem = pSnap->GetItem(Index);
		int ItemType = pSnap->GetItemType(Index);

		if(ItemType == NETOBJTYPE_PROJECTILE)
		{
			// for antiping: if the projectile netobjects from the server contains extra data, this is removed and the original content restored before recording demo
			CNetObj_Projectile *pProj = (CNetObj_Projectile *)((void *)pItem->Data());
			DemoObjectRemoveExtraProjectileInfo(pProj);
		}
		else if(ItemType == NETOBJTYPE_DDNETSPECTATORINFO)
		{
			// always record local camera info as follow mode
			CNetObj_DDNetSpectatorInfo *pDDNetSpectatorInfo = (CNetObj_DDNetSpectatorInfo *)((void *)pItem->Data());
			pDDNetSpectatorInfo->m_HasCameraInfo = true;
			pDDNetSpectatorInfo->m_Zoom = QmCameraEffects::EncodeZoom(m_Camera.m_Zooming ? m_Camera.m_ZoomSmoothingTarget : m_Camera.BaseZoom());
			pDDNetSpectatorInfo->m_Deadzone = m_Camera.Deadzone();
			pDDNetSpectatorInfo->m_FollowFactor = m_Camera.FollowFactor();
		}
	}
}

void CGameClient::OnRconType(bool UsernameReq)
{
	m_GameConsole.RequireUsername(UsernameReq);
}

void CGameClient::OnRconLine(const char *pLine)
{
	m_GameConsole.PrintLine(CGameConsole::CONSOLETYPE_REMOTE, pLine);
}

void CGameClient::ProcessEvents()
{
	m_PendingHammerHits.Reset();
	std::fill(std::begin(m_aConfirmedHammerHitEvent), std::end(m_aConfirmedHammerHitEvent), false);
	const int EventDummy = g_Config.m_ClDummy;
	const int EventTick = Client()->GameTick(EventDummy);
	// 旁观、暂停或没有本地角色时不会运行预测，快照仍需清理已处理的过期记录。
	QmPruneHandledPredictedEvents(m_PredictedWorld.m_PredictedEvents, EventTick, Client()->GameTickSpeed());
	if(m_SuppressEvents)
		return;

	// Dummy 切换会重新载入当前快照。相同连接、相同 tick 的事件已经消费过，
	// 不能因为重新载入快照再次播放声音或创建粒子。
	if(m_aLastProcessedEventTick[EventDummy] == EventTick)
		return;
	m_aLastProcessedEventTick[EventDummy] = EventTick;
	// 快速练习：服务器快照里的事件属于主世界那条时间线。在分支里播出来
	// 就是"开枪却冒锤击特效 / 听见另一条世界线的爆炸声"。分支只播自己
	// 预测世界产生的事件（HandlePredictedEvents），这里只保留上面的记账。
	if(m_FastPractice.Enabled())
		return;
	auto RememberConfirmedEvent = [this, EventTick](int EventId, vec2 Pos, int ExtraInfo = -1) {
		CGameWorld::CPredictedEvent Event(EventId, Pos, -1, EventTick, ExtraInfo);
		if(!Event.HasValidPosition())
			return;
		Event.m_Handled = true;
		Event.m_ServerConfirmed = true;
		(void)m_PredictedWorld.TryAppendPredictedEvent(Event);
	};

	int SnapType = IClient::SNAP_CURRENT;
	int Num = Client()->SnapNumItems(SnapType);
	for(int Index = 0; Index < Num; Index++)
	{
		const IClient::CSnapItem Item = Client()->SnapGetItem(SnapType, Index);

		// 事件公共坐标先校验，避免构造确认记录或提交音效/粒子后才遇到越界取整。
		switch(Item.m_Type)
		{
		case NETEVENTTYPE_DAMAGEIND:
		case NETEVENTTYPE_EXPLOSION:
		case NETEVENTTYPE_HAMMERHIT:
		case NETEVENTTYPE_BIRTHDAY:
		case NETEVENTTYPE_FINISH:
		case NETEVENTTYPE_SPAWN:
		case NETEVENTTYPE_DEATH:
		case NETEVENTTYPE_SOUNDWORLD:
		case NETEVENTTYPE_MAPSOUNDWORLD:
		{
			const auto *pEvent = static_cast<const CNetEvent_Common *>(Item.m_pData);
			if(!QmCollision::CanRoundPosition(vec2(pEvent->m_X, pEvent->m_Y)))
				continue;
			break;
		}
		default:
			break;
		}

		// TODO: We don't have enough info about us, others, to know a correct alpha or volume value.
		const float Alpha = 1.0f;
		const float Volume = 1.0f;

		if(Item.m_Type == NETEVENTTYPE_DAMAGEIND)
		{
			const CNetEvent_DamageInd *pEvent = (const CNetEvent_DamageInd *)Item.m_pData;

			vec2 DamageIndPos = vec2(pEvent->m_X, pEvent->m_Y);
			int Owner = -1;
			bool UnplayedMatch = false;
			const bool PredictedHandled = m_PredictedWorld.CheckPredictedEventHandled(CGameWorld::CPredictedEvent(Item.m_Type, DamageIndPos, -1, Client()->GameTick(g_Config.m_ClDummy), pEvent->m_Angle), &UnplayedMatch, &Owner);
			if(!PredictedHandled)
			{
				m_Effects.DamageIndicator(vec2(pEvent->m_X, pEvent->m_Y), direction(pEvent->m_Angle / 256.0f), Alpha);
				RememberConfirmedEvent(Item.m_Type, DamageIndPos, pEvent->m_Angle);
			}
			else if(UnplayedMatch)
			{
				// 确认先于预测播放到达：预测事件被标记但还没真正显示，快照路径代播一次。
				m_Effects.DamageIndicator(DamageIndPos, direction(pEvent->m_Angle / 256.0f), QmKnownOwnerEventAlpha(this, Owner));
			}
		}
		else if(Item.m_Type == NETEVENTTYPE_EXPLOSION)
		{
			const CNetEvent_Explosion *pEvent = (const CNetEvent_Explosion *)Item.m_pData;

			vec2 ExplosionPos = vec2(pEvent->m_X, pEvent->m_Y);
			int Owner = -1;
			bool UnplayedMatch = false;
			const bool PredictedHandled = m_PredictedWorld.CheckPredictedEventHandled(CGameWorld::CPredictedEvent(Item.m_Type, ExplosionPos, -1, Client()->GameTick(g_Config.m_ClDummy)), &UnplayedMatch, &Owner);
			if(!PredictedHandled)
			{
				const float ExplosionAlpha = QmKnownOwnerEventAlpha(this, QmInferExplosionOwner(this, ExplosionPos));
				m_Effects.Explosion(ExplosionPos, ExplosionAlpha);
				RememberConfirmedEvent(Item.m_Type, ExplosionPos);
			}
			else if(UnplayedMatch)
			{
				// 确认先于预测播放到达：代播一次，防止爆炸特效/声音丢失。
				const float ExplosionAlpha = QmKnownOwnerEventAlpha(this, Owner >= 0 ? Owner : QmInferExplosionOwner(this, ExplosionPos));
				m_Effects.Explosion(ExplosionPos, ExplosionAlpha);
			}
		}
		else if(Item.m_Type == NETEVENTTYPE_HAMMERHIT)
		{
			const CNetEvent_HammerHit *pEvent = (const CNetEvent_HammerHit *)Item.m_pData;
			const vec2 HammerHitPos(pEvent->m_X, pEvent->m_Y);
			bool RenderEffect = true;
			(void)m_PendingHammerHits.TryAppend({HammerHitPos,
				Client()->GameTick(g_Config.m_ClDummy),
				g_Config.m_ClDummy,
				Index,
				RenderEffect});
		}
		else if(Item.m_Type == NETEVENTTYPE_BIRTHDAY)
		{
			const CNetEvent_Birthday *pEvent = (const CNetEvent_Birthday *)Item.m_pData;
			m_Effects.Confetti(vec2(pEvent->m_X, pEvent->m_Y), Alpha);
		}
		else if(Item.m_Type == NETEVENTTYPE_FINISH)
		{
			const CNetEvent_Finish *pEvent = (const CNetEvent_Finish *)Item.m_pData;
			m_Effects.Confetti(vec2(pEvent->m_X, pEvent->m_Y), Alpha);
		}
		else if(Item.m_Type == NETEVENTTYPE_SPAWN)
		{
			m_SpawnEventsProcessed++;
			const CNetEvent_Spawn *pEvent = (const CNetEvent_Spawn *)Item.m_pData;
			m_SpawnEffectsDispatched += m_Effects.PlayerSpawn(vec2(pEvent->m_X, pEvent->m_Y), Alpha, Volume);
		}
		else if(Item.m_Type == NETEVENTTYPE_DEATH)
		{
			const CNetEvent_Death *pEvent = (const CNetEvent_Death *)Item.m_pData;
			m_Effects.PlayerDeath(vec2(pEvent->m_X, pEvent->m_Y), pEvent->m_ClientId, QmKnownOwnerEventAlpha(this, pEvent->m_ClientId));
		}
		else if(Item.m_Type == NETEVENTTYPE_SOUNDWORLD)
		{
			const CNetEvent_SoundWorld *pEvent = (const CNetEvent_SoundWorld *)Item.m_pData;
			if(Client()->IsSixup() && pEvent->m_SoundId == SOUND_PLAYER_AIRJUMP)
			{
				m_Effects.AirJump(vec2(pEvent->m_X, pEvent->m_Y), Alpha, Volume);
				continue;
			}

			if(!Config()->m_SndGame)
				continue;

			const SQmFocusModeDecisions Focus = GetQmFocusModeDecisions();
			if(pEvent->m_SoundId == SOUND_PLAYER_JUMP && !Focus.m_AirJump.m_PlaySound)
				continue;
			if(pEvent->m_SoundId == SOUND_PLAYER_DIE && !Focus.m_PlayDeathOrSpawnSound)
				continue;

			if(m_GameInfo.m_RaceSounds && ((pEvent->m_SoundId == SOUND_GUN_FIRE && !g_Config.m_SndGun) || (pEvent->m_SoundId == SOUND_PLAYER_PAIN_LONG && !g_Config.m_SndLongPain)))
				continue;

			vec2 SoundPos = vec2(pEvent->m_X, pEvent->m_Y);
			bool UnplayedMatch = false;
			const bool PredictedHandled = m_PredictedWorld.CheckPredictedEventHandled(CGameWorld::CPredictedEvent(Item.m_Type, SoundPos, -1, Client()->GameTick(g_Config.m_ClDummy), pEvent->m_SoundId), &UnplayedMatch);
			if(g_Config.m_DbgPredictEvents)
				dbg_msg("pred_event", "snapshot sound=%d snaptick=%d pos=%.1f,%.1f predicted_handled=%d unplayed=%d", pEvent->m_SoundId, EventTick, SoundPos.x, SoundPos.y, PredictedHandled, UnplayedMatch);
			if(!PredictedHandled)
			{
				m_Sounds.PlayAt(CSounds::CHN_WORLD, pEvent->m_SoundId, 1.0f, SoundPos);
				RememberConfirmedEvent(Item.m_Type, SoundPos, pEvent->m_SoundId);
			}
			else if(UnplayedMatch)
			{
				// 确认先于预测播放到达：预测事件被标记但从未发声，快照路径代播一次。
				m_Sounds.PlayAt(CSounds::CHN_WORLD, pEvent->m_SoundId, 1.0f, SoundPos);
			}
		}
		else if(Item.m_Type == NETEVENTTYPE_MAPSOUNDWORLD)
		{
			CNetEvent_MapSoundWorld *pEvent = (CNetEvent_MapSoundWorld *)Item.m_pData;
			if(!Config()->m_SndGame)
				continue;

			m_MapSounds.PlayAt(CSounds::CHN_WORLD, pEvent->m_SoundId, vec2(pEvent->m_X, pEvent->m_Y));
		}
	}
}

void CGameClient::FinalizeHammerHitEvents()
{
	// 与 ProcessEvents 同一条世界线边界：练习时服务器确认的锤击事件不能
	// 在分支里补播，也不能把"已确认"记录写进分支的预测事件队列。
	if(m_FastPractice.Enabled())
	{
		m_PendingHammerHits.Reset();
		return;
	}
	auto RememberConfirmedEvent = [this](vec2 Pos, int AttackerId, int TargetId, int SnapshotTick) {
		CGameWorld::CPredictedEvent Event(NETEVENTTYPE_HAMMERHIT, Pos, AttackerId, SnapshotTick, TargetId);
		if(!Event.HasValidPosition())
			return;
		Event.m_Handled = true;
		Event.m_ServerConfirmed = true;
		(void)m_PredictedWorld.TryAppendPredictedEvent(Event);
	};

	for(const CQmPendingHammerHits::SEvent &Event : m_PendingHammerHits.Events())
	{
		const SQmHammerHitMatch Match = QmInferHammerHit(this, Event.m_Pos, Event.m_SnapshotTick);
		bool TargetWoke = false;
		if(Match.m_TargetId >= 0 && Match.m_TargetId < MAX_CLIENTS)
		{
			const CSnapState::CCharacterInfo &Character = m_Snap.m_aCharacters[Match.m_TargetId];
			TargetWoke = Character.m_HasExtendedData && Character.m_pPrevExtendedData != nullptr &&
				     QmIsHammerWakeupTransition(Character.m_pPrevExtendedData->m_FreezeEnd, Character.m_ExtendedData.m_FreezeEnd, Event.m_SnapshotTick);
		}

		const SQmHammerHitRecord Hit = {
			Match.m_AttackerId,
			Match.m_TargetId,
			Event.m_SnapshotTick,
			Event.m_EventOrdinal,
			Event.m_Pos,
			Event.m_Connection,
			TargetWoke};
		if((IsLocalClientId(Hit.m_AttackerId) || IsLocalClientId(Hit.m_TargetId)) && m_HammerHitTracker.Record(Hit))
			HandleConfirmedHammerHit(Hit);

		// QmClient: 严格匹配需要完整推断出 attacker+target；target 归属推断
		// 失败时（多目标歧义/目标已飞走/快照样本不足），特效去重退化为
		// "本地攻击者 + 位置窗口"匹配——预测事件只可能由本地角色产生，
		// 因此只对本地攻击者做兜底，避免吞掉别人锤击的合法特效。
		bool PredictedHandled = false;
		bool UnplayedMatch = false;
		if(Match.m_AttackerId >= 0 && Match.m_TargetId >= 0)
			PredictedHandled = m_PredictedWorld.CheckPredictedHammerHitHandled(CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, Event.m_Pos, Match.m_AttackerId, Event.m_SnapshotTick, Match.m_TargetId), &UnplayedMatch);
		if(!PredictedHandled && Match.m_AttackerId >= 0 && IsLocalClientId(Match.m_AttackerId))
			PredictedHandled = m_PredictedWorld.CheckPredictedHammerHitHandledLoose(Match.m_AttackerId, Event.m_Pos, Event.m_SnapshotTick);
		// UnplayedMatch：确认命中"预测已创建但尚未播放"的事件 → 快照路径代播，
		// 防止特效（含声音）因确认先于预测播放而整体丢失。
		const int64_t Now = time_get_nanoseconds().count();
		const bool DuplicateDelivery = QmIsDuplicateHammerHitEffect(m_LastHammerEffect, Hit, Now - m_LastHammerEffectTime);
		if(Event.m_RenderEffect && (!PredictedHandled || UnplayedMatch))
		{
			if(DuplicateDelivery)
			{
				if(g_Config.m_DbgPredictEvents)
					dbg_msg("pred_event", "hammerhit-effect duplicate-delivery suppressed snaptick=%d pos=%.1f,%.1f", Event.m_SnapshotTick, Event.m_Pos.x, Event.m_Pos.y);
			}
			else
			{
				m_LastHammerEffect = Hit;
				m_LastHammerEffectTime = Now;
				if(g_Config.m_DbgPredictEvents)
					dbg_msg("pred_event", "hammerhit-effect source=snapshot snaptick=%d pos=%.1f,%.1f attacker=%d target=%d", Event.m_SnapshotTick, Event.m_Pos.x, Event.m_Pos.y, Match.m_AttackerId, Match.m_TargetId);
				const float HammerHitAlpha = QmKnownOwnerEventAlpha(this, Match.m_AttackerId);
				m_Effects.HammerHit(Event.m_Pos, HammerHitAlpha, 1.0f);
				if(Match.m_AttackerId >= 0 && Match.m_TargetId >= 0)
					RememberConfirmedEvent(Event.m_Pos, Match.m_AttackerId, Match.m_TargetId, Event.m_SnapshotTick);
			}
		}
	}
	m_PendingHammerHits.Reset();
}

static CGameInfo GetGameInfo(const CNetObj_GameInfoEx *pInfoEx, int InfoExSize, const CServerInfo *pFallbackServerInfo)
{
	int Version = -1;
	if(InfoExSize >= 12)
	{
		Version = pInfoEx->m_Version;
	}
	else if(InfoExSize >= 8)
	{
		Version = minimum(pInfoEx->m_Version, 4);
	}
	else if(InfoExSize >= 4)
	{
		Version = 0;
	}
	int Flags = 0;
	if(Version >= 0)
	{
		Flags = pInfoEx->m_Flags;
	}
	int Flags2 = 0;
	if(Version >= 5)
	{
		Flags2 = pInfoEx->m_Flags2;
	}
	bool Race;
	bool FastCap;
	bool FNG;
	bool DDRace;
	bool DDNet;
	bool BlockWorlds;
	bool City;
	bool Vanilla;
	bool Plus;
	bool FDDrace;
	if(Version < 1)
	{
		// The game type is intentionally only available inside this
		// `if`. Game type sniffing should be avoided and ideally not
		// extended. Mods should set the relevant game flags instead.
		const char *pGameType = pFallbackServerInfo->m_aGameType;
		Race = str_find_nocase(pGameType, "race") || str_find_nocase(pGameType, "fastcap");
		FastCap = str_find_nocase(pGameType, "fastcap");
		FNG = str_find_nocase(pGameType, "fng");
		DDRace = str_find_nocase(pGameType, "ddrace") || str_find_nocase(pGameType, "mkrace");
		DDNet = str_find_nocase(pGameType, "ddracenet") || str_find_nocase(pGameType, "ddnet");
		BlockWorlds = str_startswith(pGameType, "bw  ") || str_comp_nocase(pGameType, "bw") == 0;
		City = str_find_nocase(pGameType, "city");
		Vanilla = str_comp(pGameType, "DM") == 0 || str_comp(pGameType, "TDM") == 0 || str_comp(pGameType, "CTF") == 0;
		Plus = str_find(pGameType, "+");
		FDDrace = false;
	}
	else
	{
		Race = Flags & GAMEINFOFLAG_GAMETYPE_RACE;
		FastCap = Flags & GAMEINFOFLAG_GAMETYPE_FASTCAP;
		FNG = Flags & GAMEINFOFLAG_GAMETYPE_FNG;
		DDRace = Flags & GAMEINFOFLAG_GAMETYPE_DDRACE;
		DDNet = Flags & GAMEINFOFLAG_GAMETYPE_DDNET;
		BlockWorlds = Flags & GAMEINFOFLAG_GAMETYPE_BLOCK_WORLDS;
		Vanilla = Flags & GAMEINFOFLAG_GAMETYPE_VANILLA;
		Plus = Flags & GAMEINFOFLAG_GAMETYPE_PLUS;
		City = Version >= 5 && Flags2 & GAMEINFOFLAG2_GAMETYPE_CITY;
		FDDrace = Version >= 6 && Flags2 & GAMEINFOFLAG2_GAMETYPE_FDDRACE;

		// Ensure invariants upheld by the server info parsing business.
		DDRace = DDRace || DDNet || FDDrace;
		Race = Race || FastCap || DDRace;
	}

	CGameInfo Info;
	Info.m_Fng = FNG;
	Info.m_FlagStartsRace = FastCap;
	Info.m_TimeScore = Race;
	Info.m_UnlimitedAmmo = Race;
	Info.m_DDRaceRecordMessage = DDRace && !DDNet;
	Info.m_RaceRecordMessage = DDNet || (Race && !DDRace);
	Info.m_RaceSounds = DDRace || FNG || BlockWorlds;
	Info.m_AllowEyeWheel = DDRace || BlockWorlds || City || Plus;
	Info.m_AllowHookColl = DDRace;
	Info.m_AllowZoom = Race || BlockWorlds || City;
	Info.m_BugDDRaceGhost = DDRace;
	Info.m_BugDDRaceInput = DDRace;
	Info.m_BugFNGLaserRange = FNG;
	Info.m_BugVanillaBounce = Vanilla;
	Info.m_PredictFNG = FNG;
	Info.m_PredictDDRace = DDRace;
	Info.m_PredictDDRaceTiles = DDRace && !BlockWorlds;
	Info.m_PredictVanilla = Vanilla || FastCap;
	Info.m_EntitiesDDNet = DDNet;
	Info.m_EntitiesDDRace = DDRace;
	Info.m_EntitiesRace = Race;
	Info.m_EntitiesFNG = FNG;
	Info.m_EntitiesVanilla = Vanilla;
	Info.m_EntitiesBW = BlockWorlds;
	Info.m_Race = Race;
	Info.m_Pvp = !Race;
	Info.m_DontMaskEntities = !DDNet;
	Info.m_AllowXSkins = false;
	Info.m_EntitiesFDDrace = FDDrace;
	Info.m_HudHealthArmor = true;
	Info.m_HudAmmo = true;
	Info.m_HudDDRace = false;
	Info.m_NoWeakHookAndBounce = false;
	Info.m_NoSkinChangeForFrozen = false;
	Info.m_DDRaceTeam = false;
	Info.m_PredictEvents = Vanilla;
	Info.m_OldLaser = false;
	Info.m_MinTeamSize = 0;
	Info.m_MaxTeamSize = 0;
	Info.m_NumDDRaceTeams = LEGACY_MAX_CLIENTS + 1;

	if(Version >= 0)
	{
		Info.m_TimeScore = Flags & GAMEINFOFLAG_TIMESCORE;
	}
	if(Version >= 2)
	{
		Info.m_FlagStartsRace = Flags & GAMEINFOFLAG_FLAG_STARTS_RACE;
		Info.m_UnlimitedAmmo = Flags & GAMEINFOFLAG_UNLIMITED_AMMO;
		Info.m_DDRaceRecordMessage = Flags & GAMEINFOFLAG_DDRACE_RECORD_MESSAGE;
		Info.m_RaceRecordMessage = Flags & GAMEINFOFLAG_RACE_RECORD_MESSAGE;
		Info.m_AllowEyeWheel = Flags & GAMEINFOFLAG_ALLOW_EYE_WHEEL;
		Info.m_AllowHookColl = Flags & GAMEINFOFLAG_ALLOW_HOOK_COLL;
		Info.m_AllowZoom = Flags & GAMEINFOFLAG_ALLOW_ZOOM;
		Info.m_BugDDRaceGhost = Flags & GAMEINFOFLAG_BUG_DDRACE_GHOST;
		Info.m_BugDDRaceInput = Flags & GAMEINFOFLAG_BUG_DDRACE_INPUT;
		Info.m_BugFNGLaserRange = Flags & GAMEINFOFLAG_BUG_FNG_LASER_RANGE;
		Info.m_BugVanillaBounce = Flags & GAMEINFOFLAG_BUG_VANILLA_BOUNCE;
		Info.m_PredictFNG = Flags & GAMEINFOFLAG_PREDICT_FNG;
		Info.m_PredictDDRace = Flags & GAMEINFOFLAG_PREDICT_DDRACE;
		Info.m_PredictDDRaceTiles = Flags & GAMEINFOFLAG_PREDICT_DDRACE_TILES;
		Info.m_PredictVanilla = Flags & GAMEINFOFLAG_PREDICT_VANILLA;
		Info.m_EntitiesDDNet = Flags & GAMEINFOFLAG_ENTITIES_DDNET;
		Info.m_EntitiesDDRace = Flags & GAMEINFOFLAG_ENTITIES_DDRACE;
		Info.m_EntitiesRace = Flags & GAMEINFOFLAG_ENTITIES_RACE;
		Info.m_EntitiesFNG = Flags & GAMEINFOFLAG_ENTITIES_FNG;
		Info.m_EntitiesVanilla = Flags & GAMEINFOFLAG_ENTITIES_VANILLA;
	}
	if(Version >= 3)
	{
		Info.m_Race = Flags & GAMEINFOFLAG_RACE;
		Info.m_DontMaskEntities = Flags & GAMEINFOFLAG_DONT_MASK_ENTITIES;
	}
	if(Version >= 4)
	{
		Info.m_EntitiesBW = Flags & GAMEINFOFLAG_ENTITIES_BW;
	}
	if(Version >= 5)
	{
		Info.m_AllowXSkins = Flags2 & GAMEINFOFLAG2_ALLOW_X_SKINS;
	}
	if(Version >= 6)
	{
		Info.m_EntitiesFDDrace = Flags2 & GAMEINFOFLAG2_ENTITIES_FDDRACE;
	}
	if(Version >= 7)
	{
		Info.m_HudHealthArmor = Flags2 & GAMEINFOFLAG2_HUD_HEALTH_ARMOR;
		Info.m_HudAmmo = Flags2 & GAMEINFOFLAG2_HUD_AMMO;
		Info.m_HudDDRace = Flags2 & GAMEINFOFLAG2_HUD_DDRACE;
	}
	if(Version >= 8)
	{
		Info.m_NoWeakHookAndBounce = Flags2 & GAMEINFOFLAG2_NO_WEAK_HOOK;
	}
	if(Version >= 9)
	{
		Info.m_NoSkinChangeForFrozen = Flags2 & GAMEINFOFLAG2_NO_SKIN_CHANGE_FOR_FROZEN;
	}
	if(Version >= 10)
	{
		Info.m_DDRaceTeam = Flags2 & GAMEINFOFLAG2_DDRACE_TEAM;
	}
	if(Version >= 11)
	{
		Info.m_PredictEvents = Flags2 & GAMEINFOFLAG2_PREDICT_EVENTS;
	}
	// 官方 79184e826：OLD_LASER 追加在 Flags2 末尾，服务器不升版本号也会置位，
	// 所以不按版本门控；老服务器不发送该位时保持客户端配置回退值 false。
	Info.m_OldLaser = Flags2 & GAMEINFOFLAG2_OLD_LASER;
	if(Version >= 12)
	{
		// SecureUnpackObj 通常会用默认值填充旧对象；这里仍按实际收到的大小读取，
		// 以保护直接调用方和畸形快照。
		if(InfoExSize >= (int)(4 * sizeof(int)))
			Info.m_MinTeamSize = pInfoEx->m_MinTeamSize;
		if(InfoExSize >= (int)(5 * sizeof(int)))
			Info.m_MaxTeamSize = pInfoEx->m_MaxTeamSize;
		if(InfoExSize >= (int)(6 * sizeof(int)))
			Info.m_NumDDRaceTeams = pInfoEx->m_NumDDRaceTeams;

		// 版本 12 被最终 schema 复用；旧版 12 和过渡版 13 未提供队伍数时为零。
		if(Info.m_NumDDRaceTeams == 0)
		{
			constexpr int LEGACY_SUPPORTS_128_TEAMS = 1 << 11;
			Info.m_NumDDRaceTeams = (Flags2 & LEGACY_SUPPORTS_128_TEAMS) ? NUM_DDRACE_TEAMS : LEGACY_MAX_CLIENTS + 1;
		}
	}
	Info.m_NumDDRaceTeams = QmNormalizeNumDDRaceTeams(Info.m_NumDDRaceTeams);
	// TClient
	str_copy(Info.m_aGameType, pFallbackServerInfo->m_aGameType);

	return Info;
}

void CGameClient::InvalidateSnapshot()
{
	// clear all pointers
	mem_zero(&m_Snap, sizeof(m_Snap));
	m_Snap.m_SpecInfo.m_Zoom = 1.0f;
	m_Snap.m_LocalClientId = -1;
	m_vSnapEntities.clear();
	if(m_pClient != nullptr && (m_pClient->State() == IClient::STATE_ONLINE || m_pClient->State() == IClient::STATE_DEMOPLAYBACK))
		SnapCollectEntities();
}

void CGameClient::EvolveSnapshotCharacter(CNetObj_Character *pCharacter, int Tick)
{
	CQmAxiomQuadTimeScope EvolveQuadTime(m_Collision, pCharacter->m_Tick, Client()->GameTickSpeed());
	CWorldCore TempWorld;
	CCharacterCore TempCore = CCharacterCore();
	CTeamsCore TempTeams = CTeamsCore();
	TempCore.Init(&TempWorld, Collision(), &TempTeams);
	TempCore.Read(pCharacter);
	TempCore.m_ActiveWeapon = pCharacter->m_Weapon;

	while(pCharacter->m_Tick < Tick)
	{
		pCharacter->m_Tick++;
		m_Collision.SetQmAxiomQuadTick(pCharacter->m_Tick, Client()->GameTickSpeed());
		TempCore.Tick(false);
		TempCore.Move();
		TempCore.Quantize();
	}

	TempCore.Write(pCharacter);
}

void CGameClient::OnNewSnapshot(bool DummySwapped)
{
	UpdateQmAxiomPrediction();
	CQmAxiomQuadTimeScope QuadTime(m_Collision, Client()->GameTick(g_Config.m_ClDummy), Client()->GameTickSpeed());
	CPerfTimer SnapshotStageTimer(QmPerfEnabled());
	// 仅诊断时拆分首次快照的资源与组件耗时，不改变快照处理顺序。
	const auto LogSnapshotStage = [&](const char *pStage) {
		if(QmPerfEnabled())
			LogPerfStage(this, pStage, SnapshotStageTimer.ElapsedMs());
		SnapshotStageTimer.Reset();
	};

	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
	{
		const int DemoTick = Client()->GameTick(g_Config.m_ClDummy);
		if(m_LastDemoPlaybackStateTick != -1 && DemoTick <= m_LastDemoPlaybackStateTick)
			ResetDemoPlaybackState();
		m_LastDemoPlaybackStateTick = DemoTick;
	}
	else
	{
		m_LastDemoPlaybackStateTick = -1;
	}

	InvalidateSnapshot();

	m_NewTick = true;

	ProcessEvents();

	if(g_Config.m_DbgStress)
	{
		if((Client()->GameTick(g_Config.m_ClDummy) % 100) == 0)
		{
			char aMessage[64];
			int MsgLen = rand() % (sizeof(aMessage) - 1);
			for(int i = 0; i < MsgLen; i++)
				aMessage[i] = (char)('a' + (rand() % ('z' - 'a')));
			aMessage[MsgLen] = 0;

			m_Chat.SendChat(rand() & 1, aMessage);
		}
	}

	const CServerInfo &ServerInfo = Client()->ServerInfo();

	bool FoundGameInfoEx = false;
	bool GotSwitchStateTeam = false;
	const CNetObj_DDNetPlayer *apDDNetPlayers[MAX_CLIENTS] = {};
	bool HasUnsetDDNetFinishTimes = false;
	bool HasTrueMillisecondFinishTimes = false;
	bool GameOverStarted = false;
	m_aSwitchStateTeam[g_Config.m_ClDummy] = -1;

	for(auto &Client : m_aClients)
	{
		Client.m_SpecCharPresent = false;
	}

	// go through all the items in the snapshot and gather the info we want
	{
		m_Snap.m_aTeamSize[TEAM_RED] = m_Snap.m_aTeamSize[TEAM_BLUE] = 0;

		int Num = Client()->SnapNumItems(IClient::SNAP_CURRENT);
		for(int i = 0; i < Num; i++)
		{
			const IClient::CSnapItem Item = Client()->SnapGetItem(IClient::SNAP_CURRENT, i);

			if(Item.m_Type == NETOBJTYPE_CLIENTINFO)
			{
				const CNetObj_ClientInfo *pInfo = (const CNetObj_ClientInfo *)Item.m_pData;
				int ClientId = Item.m_Id;
				if(ClientId < MAX_CLIENTS)
				{
					CClientData *pClient = &m_aClients[ClientId];

					if(!IntsToStr(pInfo->m_aName, std::size(pInfo->m_aName), pClient->m_aName, std::size(pClient->m_aName)))
					{
						str_copy(pClient->m_aName, "nameless tee");
					}
					IntsToStr(pInfo->m_aClan, std::size(pInfo->m_aClan), pClient->m_aClan, std::size(pClient->m_aClan));
					pClient->m_Country = QmNormalizeCountryCode(pInfo->m_Country);

					IntsToStr(pInfo->m_aSkin, std::size(pInfo->m_aSkin), pClient->m_aSkinName, std::size(pClient->m_aSkinName));
					if(!CSkin::IsValidName(pClient->m_aSkinName) ||
						(!m_GameInfo.m_AllowXSkins && CSkins::IsSpecialSkin(pClient->m_aSkinName)))
					{
						str_copy(pClient->m_aSkinName, "default");
					}

					pClient->m_UseCustomColor = pInfo->m_UseCustomColor;
					pClient->m_ColorBody = pInfo->m_ColorBody;
					pClient->m_ColorFeet = pInfo->m_ColorFeet;
				}
			}
			else if(Item.m_Type == NETOBJTYPE_PLAYERINFO)
			{
				const CNetObj_PlayerInfo *pInfo = (const CNetObj_PlayerInfo *)Item.m_pData;

				if(pInfo->m_ClientId < MAX_CLIENTS && pInfo->m_ClientId == Item.m_Id)
				{
					m_aClients[pInfo->m_ClientId].m_Team = pInfo->m_Team;
					m_aClients[pInfo->m_ClientId].m_Active = true;
					m_Snap.m_apPlayerInfos[pInfo->m_ClientId] = pInfo;
					m_Snap.m_apPrevPlayerInfos[pInfo->m_ClientId] = static_cast<const CNetObj_PlayerInfo *>(Client()->SnapFindItem(IClient::SNAP_PREV, Item.m_Type, pInfo->m_ClientId));
					m_Snap.m_NumPlayers++;

					if(pInfo->m_Local)
					{
						m_Snap.m_LocalClientId = pInfo->m_ClientId;
						m_Snap.m_pLocalInfo = pInfo;

						if(pInfo->m_Team == TEAM_SPECTATORS)
						{
							m_Snap.m_SpecInfo.m_Active = true;
						}
					}

					m_Snap.m_HighestClientId = maximum(m_Snap.m_HighestClientId, pInfo->m_ClientId);

					// calculate team-balance
					if(pInfo->m_Team != TEAM_SPECTATORS)
					{
						m_Snap.m_aTeamSize[pInfo->m_Team]++;
						if(!m_aStats[pInfo->m_ClientId].IsActive())
							m_aStats[pInfo->m_ClientId].JoinGame(Client()->GameTick(g_Config.m_ClDummy));
					}
					else if(m_aStats[pInfo->m_ClientId].IsActive())
					{
						m_aStats[pInfo->m_ClientId].JoinSpec(Client()->GameTick(g_Config.m_ClDummy));
					}
				}
			}
			else if(Item.m_Type == NETOBJTYPE_DDNETPLAYER)
			{
				m_ReceivedDDNetPlayer = true;
				const CNetObj_DDNetPlayer *pInfo = (const CNetObj_DDNetPlayer *)Item.m_pData;
				if(Item.m_Id < MAX_CLIENTS)
				{
					m_aClients[Item.m_Id].m_AuthLevel = pInfo->m_AuthLevel;
					m_aClients[Item.m_Id].m_Afk = pInfo->m_Flags & EXPLAYERFLAG_AFK;
					m_aClients[Item.m_Id].m_Paused = pInfo->m_Flags & EXPLAYERFLAG_PAUSED;
					m_aClients[Item.m_Id].m_Spec = pInfo->m_Flags & EXPLAYERFLAG_SPEC;
					apDDNetPlayers[Item.m_Id] = pInfo;
					m_aClients[Item.m_Id].m_FinishTimeSeconds = pInfo->m_FinishTimeSeconds;
					m_aClients[Item.m_Id].m_FinishTimeMillis = pInfo->m_FinishTimeMillis;

					if(m_aClients[Item.m_Id].m_FinishTimeSeconds == FinishTime::UNSET)
						HasUnsetDDNetFinishTimes = true;
					// 秒以下的精度只在计分板里展示一小时以内的成绩。
					else if(m_aClients[Item.m_Id].m_FinishTimeSeconds < 60 * 60 && m_aClients[Item.m_Id].m_FinishTimeMillis % 10 != 0)
						HasTrueMillisecondFinishTimes = true;

					if(Item.m_Id == m_Snap.m_LocalClientId && (m_aClients[Item.m_Id].m_Paused || m_aClients[Item.m_Id].m_Spec))
					{
						m_Snap.m_SpecInfo.m_Active = true;
					}
				}
			}
			else if(Item.m_Type == NETOBJTYPE_CHARACTER)
			{
				if(Item.m_Id < MAX_CLIENTS)
				{
					const void *pOld = Client()->SnapFindItem(IClient::SNAP_PREV, NETOBJTYPE_CHARACTER, Item.m_Id);
					m_Snap.m_aCharacters[Item.m_Id].m_Cur = *((const CNetObj_Character *)Item.m_pData);
					if(pOld)
					{
						m_Snap.m_aCharacters[Item.m_Id].m_Active = true;
						m_Snap.m_aCharacters[Item.m_Id].m_Prev = *((const CNetObj_Character *)pOld);

						// 快照中的角色 tick 可以取任意 int，用宽类型计算三秒追帧上限。
						const int64_t MaxEvolveTicks = 3LL * Client()->GameTickSpeed();
						const bool EvolvePrev = static_cast<int64_t>(Client()->PrevGameTick(g_Config.m_ClDummy)) - m_Snap.m_aCharacters[Item.m_Id].m_Prev.m_Tick <= MaxEvolveTicks;
						const bool EvolveCur = static_cast<int64_t>(Client()->GameTick(g_Config.m_ClDummy)) - m_Snap.m_aCharacters[Item.m_Id].m_Cur.m_Tick <= MaxEvolveTicks;

						// reuse the result from the previous evolve if the snapped character didn't change since the previous snapshot
						if(EvolveCur && m_aClients[Item.m_Id].m_Evolved.m_Tick == Client()->PrevGameTick(g_Config.m_ClDummy))
						{
							if(mem_comp(&m_Snap.m_aCharacters[Item.m_Id].m_Prev, &m_aClients[Item.m_Id].m_Snapped, sizeof(CNetObj_Character)) == 0)
								m_Snap.m_aCharacters[Item.m_Id].m_Prev = m_aClients[Item.m_Id].m_Evolved;
							if(mem_comp(&m_Snap.m_aCharacters[Item.m_Id].m_Cur, &m_aClients[Item.m_Id].m_Snapped, sizeof(CNetObj_Character)) == 0)
								m_Snap.m_aCharacters[Item.m_Id].m_Cur = m_aClients[Item.m_Id].m_Evolved;
						}

						if(EvolvePrev && m_Snap.m_aCharacters[Item.m_Id].m_Prev.m_Tick)
							EvolveSnapshotCharacter(&m_Snap.m_aCharacters[Item.m_Id].m_Prev, Client()->PrevGameTick(g_Config.m_ClDummy));
						if(EvolveCur && m_Snap.m_aCharacters[Item.m_Id].m_Cur.m_Tick)
							EvolveSnapshotCharacter(&m_Snap.m_aCharacters[Item.m_Id].m_Cur, Client()->GameTick(g_Config.m_ClDummy));

						m_aClients[Item.m_Id].m_Snapped = *((const CNetObj_Character *)Item.m_pData);
						m_aClients[Item.m_Id].m_Evolved = m_Snap.m_aCharacters[Item.m_Id].m_Cur;
					}
					else
					{
						m_aClients[Item.m_Id].m_Evolved.m_Tick = -1;
					}
				}
			}
			else if(Item.m_Type == NETOBJTYPE_DDNETCHARACTER)
			{
				const CNetObj_DDNetCharacter *pCharacterData = (const CNetObj_DDNetCharacter *)Item.m_pData;

				if(Item.m_Id < MAX_CLIENTS)
				{
					m_Snap.m_aCharacters[Item.m_Id].m_ExtendedData = *pCharacterData;
					m_Snap.m_aCharacters[Item.m_Id].m_pPrevExtendedData = (const CNetObj_DDNetCharacter *)Client()->SnapFindItem(IClient::SNAP_PREV, NETOBJTYPE_DDNETCHARACTER, Item.m_Id);
					m_Snap.m_aCharacters[Item.m_Id].m_HasExtendedData = true;
					m_Snap.m_aCharacters[Item.m_Id].m_HasExtendedDisplayInfo = false;
					if(pCharacterData->m_JumpedTotal != -1)
					{
						m_Snap.m_aCharacters[Item.m_Id].m_HasExtendedDisplayInfo = true;
					}
					CClientData *pClient = &m_aClients[Item.m_Id];
					// Collision
					pClient->m_Solo = pCharacterData->m_Flags & CHARACTERFLAG_SOLO;
					pClient->m_Jetpack = pCharacterData->m_Flags & CHARACTERFLAG_JETPACK;
					pClient->m_CollisionDisabled = pCharacterData->m_Flags & CHARACTERFLAG_COLLISION_DISABLED;
					pClient->m_HammerHitDisabled = pCharacterData->m_Flags & CHARACTERFLAG_HAMMER_HIT_DISABLED;
					pClient->m_GrenadeHitDisabled = pCharacterData->m_Flags & CHARACTERFLAG_GRENADE_HIT_DISABLED;
					pClient->m_LaserHitDisabled = pCharacterData->m_Flags & CHARACTERFLAG_LASER_HIT_DISABLED;
					pClient->m_ShotgunHitDisabled = pCharacterData->m_Flags & CHARACTERFLAG_SHOTGUN_HIT_DISABLED;
					pClient->m_HookHitDisabled = pCharacterData->m_Flags & CHARACTERFLAG_HOOK_HIT_DISABLED;
					pClient->m_Super = pCharacterData->m_Flags & CHARACTERFLAG_SUPER;
					pClient->m_Invincible = pCharacterData->m_Flags & CHARACTERFLAG_INVINCIBLE;

					// Endless
					pClient->m_EndlessHook = pCharacterData->m_Flags & CHARACTERFLAG_ENDLESS_HOOK;
					pClient->m_EndlessJump = pCharacterData->m_Flags & CHARACTERFLAG_ENDLESS_JUMP;

					// Freeze
					pClient->m_FreezeEnd = pCharacterData->m_FreezeEnd;
					pClient->m_DeepFrozen = pCharacterData->m_FreezeEnd == -1;
					pClient->m_LiveFrozen = (pCharacterData->m_Flags & CHARACTERFLAG_MOVEMENTS_DISABLED) != 0;
					pClient->m_IsInFreeze = (pCharacterData->m_Flags & CHARACTERFLAG_IN_FREEZE) != 0;
					QmHudObserveTeeCharacterSnapshot(pClient->m_HudFrozenTeeState, true, Client()->GameTick(g_Config.m_ClDummy));

					// Telegun
					pClient->m_HasTelegunGrenade = pCharacterData->m_Flags & CHARACTERFLAG_TELEGUN_GRENADE;
					pClient->m_HasTelegunGun = pCharacterData->m_Flags & CHARACTERFLAG_TELEGUN_GUN;
					pClient->m_HasTelegunLaser = pCharacterData->m_Flags & CHARACTERFLAG_TELEGUN_LASER;

					pClient->m_Predicted.ReadDDNet(pCharacterData);

					m_Teams.SetSolo(Item.m_Id, pClient->m_Solo);
				}
			}
			else if(Item.m_Type == NETOBJTYPE_SPECCHAR)
			{
				const CNetObj_SpecChar *pSpecCharData = (const CNetObj_SpecChar *)Item.m_pData;

				if(Item.m_Id < MAX_CLIENTS)
				{
					CClientData *pClient = &m_aClients[Item.m_Id];
					pClient->m_SpecCharPresent = true;
					pClient->m_SpecChar.x = pSpecCharData->m_X;
					pClient->m_SpecChar.y = pSpecCharData->m_Y;
				}
			}
			else if(Item.m_Type == NETOBJTYPE_SPECTATORINFO)
			{
				m_Snap.m_pSpectatorInfo = (const CNetObj_SpectatorInfo *)Item.m_pData;
				m_Snap.m_pPrevSpectatorInfo = (const CNetObj_SpectatorInfo *)Client()->SnapFindItem(IClient::SNAP_PREV, NETOBJTYPE_SPECTATORINFO, Item.m_Id);

				// needed for 0.7 survival
				// to auto spec players when dead
				if(Client()->IsSixup())
					m_Snap.m_SpecInfo.m_Active = true;
				m_Snap.m_SpecInfo.m_SpectatorId = m_Snap.m_pSpectatorInfo->m_SpectatorId;
			}
			else if(Item.m_Type == NETOBJTYPE_DDNETSPECTATORINFO)
			{
				const CNetObj_DDNetSpectatorInfo *pDDNetSpecInfo = (const CNetObj_DDNetSpectatorInfo *)Item.m_pData;
				m_Snap.m_SpecInfo.m_HasCameraInfo = pDDNetSpecInfo->m_HasCameraInfo;
				m_Snap.m_SpecInfo.m_Zoom = pDDNetSpecInfo->m_Zoom / 1000.0f;
				m_Snap.m_SpecInfo.m_Deadzone = pDDNetSpecInfo->m_Deadzone;
				m_Snap.m_SpecInfo.m_FollowFactor = pDDNetSpecInfo->m_FollowFactor;
			}
			else if(Item.m_Type == NETOBJTYPE_SPECTATORCOUNT)
			{
				m_Snap.m_pSpectatorCount = (const CNetObj_SpectatorCount *)Item.m_pData;
			}
			else if(Item.m_Type == NETOBJTYPE_GAMEINFO)
			{
				m_Snap.m_pGameInfoObj = (const CNetObj_GameInfo *)Item.m_pData;
				const bool CurrentTickGameOver = (m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER) != 0;
				const bool CurrentTickGamePaused = (m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED) != 0;
				if(!m_GameOver && CurrentTickGameOver)
					GameOverStarted = true;
				else if(m_GameOver && !CurrentTickGameOver)
					OnStartGame();
				// Handle case that a new round is started (RoundStartTick changed)
				// New round is usually started after `restart` on server
				if(m_Snap.m_pGameInfoObj->m_RoundStartTick != m_LastRoundStartTick && !(CurrentTickGameOver || CurrentTickGamePaused || m_GamePaused))
					OnStartRound();
				m_LastRoundStartTick = m_Snap.m_pGameInfoObj->m_RoundStartTick;
				m_GameOver = CurrentTickGameOver;
				m_GamePaused = CurrentTickGamePaused;
			}
			else if(Item.m_Type == NETOBJTYPE_GAMEINFOEX)
			{
				if(FoundGameInfoEx)
				{
					continue;
				}
				FoundGameInfoEx = true;
				m_GameInfo = GetGameInfo((const CNetObj_GameInfoEx *)Item.m_pData, Item.m_DataSize, &ServerInfo);
				// GAMEINFOEX 才是本局最终的玩法信息；服务器浏览器预热的槽位可能
				// 与真实服务器不同，确认后切换到实际 entities 资源，避免进服
				// 资源准备帧再退回同步纹理构建。
				m_MapImages.PrewarmEntitiesForGameInfo(m_GameInfo);
			}
			else if(Item.m_Type == NETOBJTYPE_GAMEDATA)
			{
				m_Snap.m_pGameDataObj = static_cast<const CNetObj_GameData *>(Item.m_pData);
				m_Snap.m_pPrevGameDataObj = static_cast<const CNetObj_GameData *>(Client()->SnapFindItem(IClient::SNAP_PREV, Item.m_Type, Item.m_Id));
				if(m_Snap.m_pGameDataObj->m_FlagCarrierRed == FLAG_TAKEN)
				{
					if(m_aFlagDropTick[TEAM_RED] == 0)
						m_aFlagDropTick[TEAM_RED] = Client()->GameTick(g_Config.m_ClDummy);
				}
				else
				{
					m_aFlagDropTick[TEAM_RED] = 0;
				}
				if(m_Snap.m_pGameDataObj->m_FlagCarrierBlue == FLAG_TAKEN)
				{
					if(m_aFlagDropTick[TEAM_BLUE] == 0)
						m_aFlagDropTick[TEAM_BLUE] = Client()->GameTick(g_Config.m_ClDummy);
				}
				else
				{
					m_aFlagDropTick[TEAM_BLUE] = 0;
				}
				if(m_LastFlagCarrierRed == FLAG_ATSTAND && m_Snap.m_pGameDataObj->m_FlagCarrierRed >= 0)
					OnFlagGrab(TEAM_RED);
				else if(m_LastFlagCarrierBlue == FLAG_ATSTAND && m_Snap.m_pGameDataObj->m_FlagCarrierBlue >= 0)
					OnFlagGrab(TEAM_BLUE);

				m_LastFlagCarrierRed = m_Snap.m_pGameDataObj->m_FlagCarrierRed;
				m_LastFlagCarrierBlue = m_Snap.m_pGameDataObj->m_FlagCarrierBlue;
			}
			else if(Item.m_Type == NETOBJTYPE_FLAG)
			{
				const CNetObj_Flag *pPrevFlag = static_cast<const CNetObj_Flag *>(Client()->SnapFindItem(IClient::SNAP_PREV, Item.m_Type, Item.m_Id));
				if(pPrevFlag == nullptr)
				{
					continue;
				}
				m_Snap.m_apFlags[m_Snap.m_NumFlags] = static_cast<const CNetObj_Flag *>(Item.m_pData);
				m_Snap.m_apPrevFlags[m_Snap.m_NumFlags] = pPrevFlag;
				++m_Snap.m_NumFlags;
			}
			else if(Item.m_Type == NETOBJTYPE_SWITCHSTATE)
			{
				if(Item.m_DataSize < 36)
				{
					continue;
				}
				const CNetObj_SwitchState *pSwitchStateData = (const CNetObj_SwitchState *)Item.m_pData;
				int Team = std::clamp(Item.m_Id, (int)TEAM_FLOCK, NUM_DDRACE_TEAMS - 1);

				int HighestSwitchNumber = std::clamp(std::max(pSwitchStateData->m_HighestSwitchNumber, Collision()->m_HighestSwitchNumber), 0, 255);
				if(HighestSwitchNumber != maximum(0, (int)m_GameWorld.m_Core.m_vSwitchers.size() - 1))
				{
					m_GameWorld.m_Core.InitSwitchers(HighestSwitchNumber);
					Collision()->m_HighestSwitchNumber = HighestSwitchNumber;
				}

				// 服务器快照只写服务器世界。练习分支有自己的开关状态，
				// CGameClient::PlayableSwitchers() 在练习时返回分支那一份，不能被这里覆盖。
				auto &vServerSwitchers = m_GameWorld.m_Core.m_vSwitchers;
				for(int j = 0; j < (int)vServerSwitchers.size(); j++)
				{
					vServerSwitchers[j].m_aStatus[Team] = (pSwitchStateData->m_aStatus[j / 32] >> (j % 32)) & 1;
				}

				if(Item.m_DataSize >= 68)
				{
					// update the endtick of up to four timed switchers
					for(int j = 0; j < (int)std::size(pSwitchStateData->m_aEndTicks); j++)
					{
						int SwitchNumber = pSwitchStateData->m_aSwitchNumbers[j];
						int EndTick = pSwitchStateData->m_aEndTicks[j];
						if(EndTick > 0 && SwitchNumber >= 0 && SwitchNumber < (int)vServerSwitchers.size())
						{
							vServerSwitchers[SwitchNumber].m_aEndTick[Team] = EndTick;
						}
					}
				}

				// update switch types
				for(auto &Switcher : vServerSwitchers)
				{
					if(Switcher.m_aStatus[Team])
						Switcher.m_aType[Team] = Switcher.m_aEndTick[Team] ? TILE_SWITCHTIMEDOPEN : TILE_SWITCHOPEN;
					else
						Switcher.m_aType[Team] = Switcher.m_aEndTick[Team] ? TILE_SWITCHTIMEDCLOSE : TILE_SWITCHCLOSE;
				}

				if(!GotSwitchStateTeam)
					m_aSwitchStateTeam[g_Config.m_ClDummy] = Team;
				else
					m_aSwitchStateTeam[g_Config.m_ClDummy] = -1;
				GotSwitchStateTeam = true;
			}
			else if(Item.m_Type == NETOBJTYPE_MAPBESTTIME)
			{
				const CNetObj_MapBestTime *pMapBestTimeData = static_cast<const CNetObj_MapBestTime *>(Item.m_pData);
				m_MapBestTimeSeconds = pMapBestTimeData->m_MapBestTimeSeconds;
				m_MapBestTimeMillis = pMapBestTimeData->m_MapBestTimeMillis;
			}
		}
	}
	if(GameOverStarted)
		OnGameOver();

	if(!FoundGameInfoEx)
	{
		m_GameInfo = GetGameInfo(nullptr, 0, &ServerInfo);
	}

	// Sv_TeamsState can arrive before the first snapshot, so derive this here instead of in the message handler
	if(m_Teams.m_IsDDRace16)
		m_Teams.m_NumDDRaceTeams = VANILLA_MAX_CLIENTS + 1;
	else if(m_GameInfo.m_NumDDRaceTeams > 0)
		m_Teams.m_NumDDRaceTeams = m_GameInfo.m_NumDDRaceTeams;
	for(auto &Teams : m_aConnectionTeams)
	{
		if(Teams.m_IsDDRace16)
			Teams.m_NumDDRaceTeams = VANILLA_MAX_CLIENTS + 1;
		else if(m_GameInfo.m_NumDDRaceTeams > 0)
			Teams.m_NumDDRaceTeams = m_GameInfo.m_NumDDRaceTeams;
	}

	LogSnapshotStage("snapshot_decode");
	RefreshConnectionLocalIds();
	// setup local pointers
	if(m_Snap.m_LocalClientId >= 0)
	{
		CSnapState::CCharacterInfo *pChr = &m_Snap.m_aCharacters[m_Snap.m_LocalClientId];
		if(pChr->m_Active)
		{
			if(!m_Snap.m_SpecInfo.m_Active)
			{
				m_Snap.m_pLocalCharacter = &pChr->m_Cur;
				m_Snap.m_pLocalPrevCharacter = &pChr->m_Prev;
				m_LocalCharacterPos = vec2(m_Snap.m_pLocalCharacter->m_X, m_Snap.m_pLocalCharacter->m_Y);
			}
		}
		else if(Client()->SnapFindItem(IClient::SNAP_PREV, NETOBJTYPE_CHARACTER, m_Snap.m_LocalClientId))
		{
			// player died
			m_Controls.OnPlayerDeath();
		}
	}

	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		// Streamer skin privacy depends on local/friend classification, so publish it before skin render info.
		m_aClients[i].m_Friend = !(i == m_Snap.m_LocalClientId || !m_Snap.m_apPlayerInfos[i] || !Friends()->IsFriend(m_aClients[i].m_aName, m_aClients[i].m_aClan, true));
		m_aClients[i].m_Foe = !(i == m_Snap.m_LocalClientId || !m_Snap.m_apPlayerInfos[i] || !Foes()->IsFriend(m_aClients[i].m_aName, m_aClients[i].m_aClan, true));
	}

	for(CClientData &Client : m_aClients)
		Client.UpdateSkinInfo();
	LogSnapshotStage("snapshot_skins");

	if(m_FastPractice.Enabled())
		m_PredictedDummyId = m_FastPractice.CurrentPracticeDummyId();
	else if(Client()->DummyConnected() && m_aLocalIds[!g_Config.m_ClDummy] >= 0)
		m_PredictedDummyId = m_aLocalIds[!g_Config.m_ClDummy];
	else
		m_PredictedDummyId = -1;
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
	{
		if(m_Snap.m_LocalClientId == -1 && m_DemoSpecId == SPEC_FOLLOW)
		{
			// TODO: can this be done in the translation layer?
			if(!Client()->IsSixup())
				m_DemoSpecId = SPEC_FREEVIEW;
		}
		if(m_DemoSpecId != SPEC_FOLLOW)
		{
			m_Snap.m_SpecInfo.m_Active = true;
			if(m_DemoSpecId > SPEC_FREEVIEW && m_Snap.m_aCharacters[m_DemoSpecId].m_Active)
				m_Snap.m_SpecInfo.m_SpectatorId = m_DemoSpecId;
			else
				m_Snap.m_SpecInfo.m_SpectatorId = SPEC_FREEVIEW;
		}
	}

	// clear out unneeded client data
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		if(!m_Snap.m_apPlayerInfos[i] && m_aClients[i].m_Active)
		{
			m_aClients[i].Reset();
			m_aStats[i].Reset();
		}
	}

	if(Client()->State() == IClient::STATE_ONLINE)
	{
		m_pDiscord->UpdatePlayerCount(m_Snap.m_NumPlayers);
	}

	// check if we received all finish times
	m_ReceivedDDNetPlayerFinishTimes = m_ReceivedDDNetPlayer && !HasUnsetDDNetFinishTimes;
	m_ReceivedDDNetPlayerFinishTimesMillis = m_ReceivedDDNetPlayer && HasTrueMillisecondFinishTimes;

	// sort player infos by name
	mem_copy(m_Snap.m_apInfoByName, m_Snap.m_apPlayerInfos, sizeof(m_Snap.m_apInfoByName));
	std::stable_sort(m_Snap.m_apInfoByName, m_Snap.m_apInfoByName + MAX_CLIENTS,
		[this](const CNetObj_PlayerInfo *pPlayer1, const CNetObj_PlayerInfo *pPlayer2) -> bool {
			if(!pPlayer2)
				return static_cast<bool>(pPlayer1);
			if(!pPlayer1)
				return false;
			return str_comp_nocase(m_aClients[pPlayer1->m_ClientId].m_aName, m_aClients[pPlayer2->m_ClientId].m_aName) < 0;
		});

	const bool Race7 = Client()->IsSixup() && m_Snap.m_pGameInfoObj && (m_Snap.m_pGameInfoObj->m_GameFlags & protocol7::GAMEFLAG_RACE);
	m_Snap.m_ScoreMode = m_GameInfo.ScoreboardMode(Race7, ServerInfo.m_aGameType);
	const bool UseFinishFields = m_Snap.m_ScoreMode.UseFinishFields(m_ReceivedDDNetPlayer, m_ReceivedDDNetPlayerFinishTimes);
	bool HasTime = false;
	bool HasPoints = false;
	for(const CNetObj_PlayerInfo *pPlayer : m_Snap.m_apInfoByName)
	{
		if(!pPlayer)
			break;
		const int ClientId = pPlayer->m_ClientId;
		const CNetObj_DDNetPlayer *pDDNetPlayer = apDDNetPlayers[ClientId];
		auto &Score = m_Snap.m_aPlayerScores[ClientId];
		Score = m_Snap.m_ScoreMode.Resolve(pPlayer->m_Score, UseFinishFields,
			pDDNetPlayer ? pDDNetPlayer->m_FinishTimeSeconds : FinishTime::UNSET, pDDNetPlayer ? pDDNetPlayer->m_FinishTimeMillis : 0);
		if(QmScoreboardEffectivePlayerTeam(pPlayer->m_Team, m_aClients[ClientId].m_Spec, IsTeamPlay()) != TEAM_SPECTATORS)
		{
			HasTime |= Score.IsTime();
			HasPoints |= Score.m_Kind == scoreboard_score::EKind::POINTS;
		}
	}
	m_Snap.m_ScoreColumn = m_Snap.m_ScoreMode.Column(HasTime, HasPoints);
	const bool UsePointsSort = m_Snap.m_ScoreMode.AllowsRankSort() && g_Config.m_QmScoreboardSortMode;

	mem_copy(m_Snap.m_apInfoByScore, m_Snap.m_apInfoByName, sizeof(m_Snap.m_apInfoByScore));
	std::stable_sort(m_Snap.m_apInfoByScore, m_Snap.m_apInfoByScore + MAX_CLIENTS,
		[this, UsePointsSort](const CNetObj_PlayerInfo *pPlayer1, const CNetObj_PlayerInfo *pPlayer2) -> bool {
			if(!pPlayer2)
				return static_cast<bool>(pPlayer1);
			if(!pPlayer1)
				return false;
			if(UsePointsSort)
			{
				const SPlayerPointsResult Points1 = m_PlayerPoints.GetPoints(m_aClients[pPlayer1->m_ClientId].m_aName);
				const SPlayerPointsResult Points2 = m_PlayerPoints.GetPoints(m_aClients[pPlayer2->m_ClientId].m_aName);
				const bool HasPoints1 = Points1.m_Status == EPointsStatus::READY;
				const bool HasPoints2 = Points2.m_Status == EPointsStatus::READY;
				if(HasPoints1 != HasPoints2)
					return HasPoints1;
				if(HasPoints1 && Points1.m_Points != Points2.m_Points)
					return Points1.m_Points > Points2.m_Points;
			}
			return m_Snap.m_aPlayerScores[pPlayer1->m_ClientId].Precedes(m_Snap.m_aPlayerScores[pPlayer2->m_ClientId]);
		});

	// sort player infos by DDRace Team (and score between)
	int Index = 0;
	for(int Team = TEAM_FLOCK; Team < NUM_DDRACE_TEAMS; ++Team)
	{
		for(int i = 0; i < MAX_CLIENTS && Index < MAX_CLIENTS; ++i)
		{
			if(m_Snap.m_apInfoByScore[i] && m_Teams.Team(m_Snap.m_apInfoByScore[i]->m_ClientId) == Team)
				m_Snap.m_apInfoByDDTeamScore[Index++] = m_Snap.m_apInfoByScore[i];
		}
	}

	// sort player infos by DDRace Team (and name between)
	Index = 0;
	for(int Team = TEAM_FLOCK; Team < NUM_DDRACE_TEAMS; ++Team)
	{
		for(int i = 0; i < MAX_CLIENTS && Index < MAX_CLIENTS; ++i)
		{
			if(m_Snap.m_apInfoByName[i] && m_Teams.Team(m_Snap.m_apInfoByName[i]->m_ClientId) == Team)
				m_Snap.m_apInfoByDDTeamName[Index++] = m_Snap.m_apInfoByName[i];
		}
	}

	if(ServerInfo.m_aGameType[0] != '0')
	{
		// Vanilla servers send laser_bounce_num 1, DDNet has laser_bounce_num 1000 since ~2014
		CTuningParams VanillaTuning;
		VanillaTuning.m_LaserBounceNum = 1;
		if(str_comp(ServerInfo.m_aGameType, "DM") != 0 && str_comp(ServerInfo.m_aGameType, "TDM") != 0 && str_comp(ServerInfo.m_aGameType, "CTF") != 0)
			m_ServerMode = SERVERMODE_MOD;
		else if(mem_comp(&VanillaTuning, &m_aTuning[g_Config.m_ClDummy], 33 * sizeof(CTuneParam)) == 0)
			m_ServerMode = SERVERMODE_PURE;
		else
			m_ServerMode = SERVERMODE_PUREMOD;
	}

	{
		// add tuning to demo when new recording was started, because server tune message was already received before
		std::bitset<RECORDER_MAX> CurrentRecordings;
		for(int i = 0; i < RECORDER_MAX; i++)
		{
			if(DemoRecorder(i)->IsRecording())
			{
				CurrentRecordings.set(i);
			}
		}
		const bool HasNewRecordings = (CurrentRecordings & ~m_ActiveRecordings).any();
		m_ActiveRecordings = CurrentRecordings;
		if(HasNewRecordings)
		{
			CMsgPacker Msg(NETMSGTYPE_SV_TUNEPARAMS);
			int *pParams = (int *)&m_aTuning[g_Config.m_ClDummy];
			for(unsigned i = 0; i < sizeof(m_aTuning[0]) / sizeof(int); i++)
				Msg.AddInt(pParams[i]);
			Client()->SendMsgActive(&Msg, MSGFLAG_RECORD | MSGFLAG_NOSEND);
			RecordDemoHudState(true);
			RecordDemoInputState(true);
			RecordDemoGamepadState(true);
		}

		for(int i = 0; i < 2; i++)
		{
			if(m_aDDRaceMsgSent[i] || !m_Snap.m_pLocalInfo)
			{
				continue;
			}
			if(i == IClient::CONN_DUMMY && !Client()->DummyConnected())
			{
				continue;
			}
			CMsgPacker Msg(NETMSGTYPE_CL_ISDDNETLEGACY, false);
			Msg.AddInt(DDNetVersion());
			Client()->SendMsg(i, &Msg, MSGFLAG_VITAL);
			m_aDDRaceMsgSent[i] = true;
		}

		if(m_Snap.m_SpecInfo.m_Active && m_MultiViewActivated)
		{
			// dont show other teams while spectating in multi view
			CNetMsg_Cl_ShowOthers Msg;
			Msg.m_Show = SHOW_OTHERS_ONLY_TEAM;
			Client()->SendPackMsgActive(&Msg, MSGFLAG_VITAL);

			// update state
			m_aShowOthers[g_Config.m_ClDummy] = SHOW_OTHERS_ONLY_TEAM;
		}
		else if(m_aShowOthers[g_Config.m_ClDummy] == SHOW_OTHERS_NOT_SET || m_aShowOthers[g_Config.m_ClDummy] != g_Config.m_ClShowOthers)
		{
			{
				CNetMsg_Cl_ShowOthers Msg;
				Msg.m_Show = g_Config.m_ClShowOthers;
				Client()->SendPackMsgActive(&Msg, MSGFLAG_VITAL);
			}

			// update state
			m_aShowOthers[g_Config.m_ClDummy] = g_Config.m_ClShowOthers;
		}

		if(m_aEnableSpectatorCount[0] == -1 || m_aEnableSpectatorCount[0] != g_Config.m_ClShowhudSpectatorCount)
		{
			CNetMsg_Cl_EnableSpectatorCount Msg;
			Msg.m_Enable = g_Config.m_ClShowhudSpectatorCount;
			Client()->SendPackMsg(0, &Msg, MSGFLAG_VITAL);
			m_aEnableSpectatorCount[0] = g_Config.m_ClShowhudSpectatorCount;
		}
		if(Client()->DummyConnected() && (m_aEnableSpectatorCount[1] == -1 || m_aEnableSpectatorCount[1] != g_Config.m_ClShowhudSpectatorCount))
		{
			CNetMsg_Cl_EnableSpectatorCount Msg;
			Msg.m_Enable = g_Config.m_ClShowhudSpectatorCount;
			Client()->SendPackMsg(1, &Msg, MSGFLAG_VITAL);
			m_aEnableSpectatorCount[1] = g_Config.m_ClShowhudSpectatorCount;
		}

		if(DummySwapped)
			m_Camera.UpdateCamera();

		const float BaseZoom = m_Camera.BaseZoom();
		float ShowDistanceZoom = BaseZoom;
		float Zoom = BaseZoom;
		if(m_Camera.m_Zooming)
		{
			if(m_Camera.m_ZoomSmoothingTarget > BaseZoom) // Zooming out
				ShowDistanceZoom = m_Camera.m_ZoomSmoothingTarget;
			else if(m_Camera.m_ZoomSmoothingTarget < BaseZoom && m_LastShowDistanceZoom > 0) // Zooming in
				ShowDistanceZoom = m_LastShowDistanceZoom;

			Zoom = m_Camera.m_ZoomSmoothingTarget;
		}

		int Deadzone = m_Camera.Deadzone();
		int FollowFactor = m_Camera.FollowFactor();

		if(m_Snap.m_SpecInfo.m_Active)
		{
			// don't send camera information when spectating
			Zoom = m_LastZoom;
			Deadzone = m_LastDeadzone;
			FollowFactor = m_LastFollowFactor;
		}

		// initialize dummy vital when first connected
		if(Client()->DummyConnected() && !m_LastDummyConnected)
		{
			{
				float x, y;
				Graphics()->CalcScreenParams(Graphics()->GameScreenAspect(), ShowDistanceZoom, &x, &y);
				auto Msg = QmCameraNetwork::ShowDistance(x, y);
				CMsgPacker Packer(&Msg);
				Msg.Pack(&Packer);
				Client()->SendMsg(IClient::CONN_DUMMY, &Packer, MSGFLAG_VITAL);
			}
			{
				auto Msg = QmCameraNetwork::CameraInfo(Zoom, Deadzone, FollowFactor);
				CMsgPacker Packer(&Msg);
				Msg.Pack(&Packer);
				Client()->SendMsg(IClient::CONN_DUMMY, &Packer, MSGFLAG_VITAL);
			}
		}

		// send show distance
		if(ShowDistanceZoom != m_LastShowDistanceZoom || Graphics()->GameScreenAspect() != m_LastScreenAspect)
		{
			float x, y;
			Graphics()->CalcScreenParams(Graphics()->GameScreenAspect(), ShowDistanceZoom, &x, &y);
			auto Msg = QmCameraNetwork::ShowDistance(x, y);
			Client()->ChecksumData()->m_Zoom = ShowDistanceZoom;
			CMsgPacker Packer(&Msg);
			Msg.Pack(&Packer);

			Client()->SendMsg(IClient::CONN_MAIN, &Packer, MSGFLAG_VITAL);
			if(Client()->DummyConnected() && m_LastDummyConnected)
				Client()->SendMsg(IClient::CONN_DUMMY, &Packer, MSGFLAG_VITAL);
		}

		// send camera info
		if(Zoom != m_LastZoom || Deadzone != m_LastDeadzone || FollowFactor != m_LastFollowFactor)
		{
			auto Msg = QmCameraNetwork::CameraInfo(Zoom, Deadzone, FollowFactor);
			CMsgPacker Packer(&Msg);
			Msg.Pack(&Packer);

			Client()->SendMsg(IClient::CONN_MAIN, &Packer, MSGFLAG_VITAL);
			if(Client()->DummyConnected() && m_LastDummyConnected)
				Client()->SendMsg(IClient::CONN_DUMMY, &Packer, MSGFLAG_VITAL);
		}

		m_LastShowDistanceZoom = ShowDistanceZoom;
		m_LastZoom = Zoom;
		m_LastScreenAspect = Graphics()->GameScreenAspect();
		m_LastDeadzone = Deadzone;
		m_LastFollowFactor = FollowFactor;
		m_LastDummyConnected = Client()->DummyConnected();
	}

	FinalizeHammerHitEvents();

	LogSnapshotStage("snapshot_metadata");
	for(size_t ComponentIndex = 0; ComponentIndex < m_vpAll.size(); ++ComponentIndex)
	{
		auto *pComponent = m_vpAll[ComponentIndex];
		CPerfTimer ComponentTimer(QmPerfEnabled());
		pComponent->OnNewSnapshot();
		if(QmPerfEnabled() && ComponentTimer.ElapsedMs() >= 2.0)
			LogPerfStage(this, m_vpAllPerfNames[ComponentIndex], ComponentTimer.ElapsedMs(), true, "callback=on_new_snapshot");
	}
	LogSnapshotStage("snapshot_components");

	// notify editor when local character moved
	UpdateEditorIngameMoved();

	// detect air jump for other players
	const int PrevGameTick = Client()->PrevGameTick(g_Config.m_ClDummy);
	const int CurGameTick = Client()->GameTick(g_Config.m_ClDummy);
	const int PredictedLocalDummy = g_Config.m_ClDummy ^ m_IsDummySwapping;
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		const auto &Character = m_Snap.m_aCharacters[i];
		if(!Character.m_Active)
			continue;

		const bool AirJumpByJumpedState = (Character.m_Cur.m_Jumped & 2) && !(Character.m_Prev.m_Jumped & 2);
		bool AirJumpByJumpCount = false;
		if(Character.m_HasExtendedDisplayInfo && Character.m_pPrevExtendedData != nullptr && Character.m_pPrevExtendedData->m_JumpedTotal != -1)
		{
			// Players with extra or endless jumps can reset the "dark feet" jumped bit
			// in the same tick, so use the monotonically increasing air-jump counter as
			// a fallback and verify it matches an upward jump impulse.
			const bool JumpedTotalIncreased = Character.m_ExtendedData.m_JumpedTotal > Character.m_pPrevExtendedData->m_JumpedTotal;
			const bool VelocityLooksLikeAirJump = Character.m_Cur.m_VelY < Character.m_Prev.m_VelY;
			AirJumpByJumpCount = JumpedTotalIncreased && VelocityLooksLikeAirJump;
		}

		if(AirJumpByJumpedState || AirJumpByJumpCount)
		{
			bool IsDummy = Client()->DummyConnected() && i == m_aLocalIds[!g_Config.m_ClDummy];
			bool IsLocalPlayer = i == m_Snap.m_LocalClientId;
			if(Client()->IsSixup() && !IsLocalPlayer)
			{
				// Sixup servers provide explicit AIR_JUMP events, handled in ProcessEvents.
				// Skip heuristic detection for non-local players to avoid duplicate triggers.
				continue;
			}

			bool UseSnapshotAirJump = false;
			if(IsLocalPlayer)
			{
				// Local air-jump effects are normally predicted. Fall back to snapshot
				// when prediction is unavailable, predicted events are disabled,
				// or the predicted AIR_JUMP event was missed in the current snap window.
				if(!Predict() || !g_Config.m_ClPredictEvents)
				{
					UseSnapshotAirJump = true;
				}
				else
				{
					const int LastPredictedAirJumpTick = m_aLastPredictedAirJumpTick[PredictedLocalDummy];
					// 这里只保存最近一次预测 tick；若它已经越过当前服务端快照，
					// 无法证明该快照中的空跳已被预测覆盖，保留快照兜底。
					UseSnapshotAirJump = LastPredictedAirJumpTick <= PrevGameTick || LastPredictedAirJumpTick > CurGameTick;
				}
			}
			else
			{
				UseSnapshotAirJump = !Predict() || !AntiPingPlayers() || !IsDummy;
			}

			if(UseSnapshotAirJump)
			{
				vec2 Pos = mix(vec2(Character.m_Prev.m_X, Character.m_Prev.m_Y),
					vec2(Character.m_Cur.m_X, Character.m_Cur.m_Y),
					Client()->IntraGameTick(g_Config.m_ClDummy));
				float Alpha = 1.0f;
				if(IsOtherTeam(i))
					Alpha = g_Config.m_ClShowOthersAlpha / 100.0f;
				const float Volume = 1.0f; // TODO snd_game_volume_others

				const bool Grounded = Collision()->IsOnGround(vec2(m_Snap.m_aCharacters[i].m_Prev.m_X, m_Snap.m_aCharacters[i].m_Prev.m_Y), CCharacterCore::PhysicalSize());
				if(!Grounded)
				{
					m_Effects.AirJump(Pos, Alpha, Volume);
				}
			}
		}
	}

	if(g_Config.m_ClFreezeStars && !m_SuppressEvents)
	{
		// CDamageInd 最多容纳 1024 个指示器，且本轮快照处理期间不会移除它们。
		int RemainingStars = 1024;
		for(int ClientId = 0; ClientId < MAX_CLIENTS && RemainingStars > 0; ++ClientId)
		{
			auto &Character = m_Snap.m_aCharacters[ClientId];
			if(Character.m_Active && Character.m_HasExtendedData && Character.m_pPrevExtendedData)
			{
				const int64_t FreezeTimeNow = static_cast<int64_t>(Character.m_ExtendedData.m_FreezeEnd) - Client()->GameTick(g_Config.m_ClDummy);
				const int64_t FreezeTimePrev = static_cast<int64_t>(Character.m_pPrevExtendedData->m_FreezeEnd) - Client()->PrevGameTick(g_Config.m_ClDummy);
				const vec2 Pos(Character.m_Cur.m_X, Character.m_Cur.m_Y);
				const int64_t StarsNow = (FreezeTimeNow + 1) / Client()->GameTickSpeed();
				const int64_t StarsPrev = (FreezeTimePrev + 1) / Client()->GameTickSpeed();
				if(StarsNow < StarsPrev || (StarsPrev == 0 && StarsNow > 0))
				{
					const float Alpha = OtherTeamAlpha(ClientId);
					if(Alpha <= 0.0f)
						continue;
					const int64_t Amount = StarsNow + 1;
					float Mid = 3 * pi / 2;
					float Min = Mid - pi / 3;
					float Max = Mid + pi / 3;
					for(int j = 0; j < Amount && RemainingStars > 0; ++j)
					{
						float Angle = mix(Min, Max, (j + 1) / (float)(Amount + 2));
						m_Effects.DamageIndicator(Pos, direction(Angle), Alpha);
						--RemainingStars;
					}
				}
			}
		}
	}

	// Record m_LastRaceTick for g_Config.m_ClConfirmDisconnect/QuitTime
	if(m_GameInfo.m_Race &&
		Client()->State() == IClient::STATE_ONLINE &&
		m_Snap.m_pGameInfoObj &&
		!m_Snap.m_SpecInfo.m_Active &&
		m_Snap.m_pLocalCharacter &&
		m_Snap.m_pLocalPrevCharacter)
	{
		const bool RaceFlag = m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_RACETIME;
		m_LastRaceTick = qm_race_timing::UpdateLastTick(m_LastRaceTick, RaceFlag, m_Snap.m_pGameInfoObj->m_WarmupTimer);
	}

	SnapCollectEntities(); // creates a collection that associates EntityEx snap items with the entities they belong to

	UpdateLocalTuning();
	m_IsDummySwapping = 0;
	LogSnapshotStage("snapshot_effects");
	if(Client()->State() != IClient::STATE_DEMOPLAYBACK)
		UpdatePrediction();
	LogSnapshotStage("snapshot_update_prediction");
	UpdateAutoTeamLock();
}

void CGameClient::UpdateAutoTeamLock()
{
	if(Client()->State() != IClient::STATE_ONLINE)
	{
		m_AutoTeamLock.Reset();
		return;
	}

	std::array<bool, NUM_DUMMIES> aConnected{};
	std::array<bool, NUM_DUMMIES> aSuppressLock{};
	std::array<int, NUM_DUMMIES> aTeams{};
	std::array<int, NUM_DUMMIES> aTeamSupers{};
	std::array<int64_t, NUM_DUMMIES> aGameTicks{};
	const bool SuppressSoloTeams = g_Config.m_QmSoloSplitAutoTeamLock != 0 && m_TClient.IsSoloSplitPending();
	for(int Connection = 0; Connection < NUM_DUMMIES; ++Connection)
	{
		const int ClientId = m_aLocalIds[Connection];
		aConnected[Connection] = ClientId >= 0 && ClientId < MAX_CLIENTS &&
					 (Connection == IClient::CONN_MAIN || Client()->DummyConnected());
		aTeams[Connection] = aConnected[Connection] ? m_aConnectionTeams[Connection].Team(ClientId) : TEAM_FLOCK;
		aTeamSupers[Connection] = m_aConnectionTeams[Connection].TeamSuper();
		aGameTicks[Connection] = Client()->GameTick(Connection);
		aSuppressLock[Connection] = SuppressSoloTeams;
	}

	const SQmAutoTeamLockPlan Plan = m_AutoTeamLock.Update(
		g_Config.m_QmAutoTeamLock != 0,
		g_Config.m_QmAutoTeamLockDelay,
		Client()->GameTickSpeed(),
		aTeams,
		aTeamSupers,
		aGameTicks,
		aConnected,
		aSuppressLock);
	for(int i = 0; i < Plan.m_RequestCount; ++i)
	{
		const SQmAutoTeamLockRequest &Request = Plan.m_aRequests[i];
		m_Chat.SendChatOnConn(Request.m_Connection, 0, "/lock 1");
	}
}

void CGameClient::ProcessTeamsState(int Conn, CUnpacker *pUnpacker)
{
	if(Conn < 0 || Conn >= NUM_DUMMIES)
		return;

	CTeamsCore &Teams = m_aConnectionTeams[Conn];
	unsigned int i;
	for(i = 0; i < MAX_CLIENTS; i++)
	{
		const int Team = pUnpacker->GetInt();
		if(!pUnpacker->Error() && Team >= TEAM_FLOCK && Team < NUM_DDRACE_TEAMS)
		{
			Teams.Team(i, Team);
			if(Conn == g_Config.m_ClDummy)
				m_Teams.Team(i, Team);
		}
		else
		{
			Teams.Team(i, 0);
			if(Conn == g_Config.m_ClDummy)
				m_Teams.Team(i, 0);
			break;
		}
	}

	if(i <= VANILLA_MAX_CLIENTS)
	{
		Teams.m_IsDDRace16 = true;
		Teams.m_NumDDRaceTeams = VANILLA_MAX_CLIENTS + 1;
		if(Conn == g_Config.m_ClDummy)
		{
			m_Teams.m_IsDDRace16 = true;
			m_Teams.m_NumDDRaceTeams = VANILLA_MAX_CLIENTS + 1;
		}
	}
	else if(m_GameInfo.m_NumDDRaceTeams > 0)
	{
		Teams.m_NumDDRaceTeams = m_GameInfo.m_NumDDRaceTeams;
		if(Conn == g_Config.m_ClDummy)
			m_Teams.m_NumDDRaceTeams = m_GameInfo.m_NumDDRaceTeams;
	}
}

void CGameClient::RefreshConnectionLocalIds()
{
	const int Active = g_Config.m_ClDummy;
	const int Other = !Active;
	m_aLocalIds[Active] = m_Snap.m_LocalClientId;
	m_aLocalIds[Other] = Other == IClient::CONN_DUMMY && !Client()->DummyConnected() ? -1 : Client()->GetLocalClientId(Other);
}

void CGameClient::UpdateEditorIngameMoved()
{
	const bool LocalCharacterMoved = m_Snap.m_pLocalCharacter && m_Snap.m_pLocalPrevCharacter && (m_Snap.m_pLocalCharacter->m_X != m_Snap.m_pLocalPrevCharacter->m_X || m_Snap.m_pLocalCharacter->m_Y != m_Snap.m_pLocalPrevCharacter->m_Y);
	if(!g_Config.m_ClEditor)
	{
		m_EditorMovementDelay = 5;
	}
	else if(m_EditorMovementDelay > 0 && !LocalCharacterMoved)
	{
		--m_EditorMovementDelay;
	}
	if(m_EditorMovementDelay == 0 && LocalCharacterMoved)
	{
		Editor()->OnIngameMoved();
	}
}

bool CGameClient::GetPotentialHammerHitArea(CCharacter *pChar, vec2 &HitPos, float &HitRadius)
{
	if(!pChar || pChar->GetActiveWeapon() != WEAPON_HAMMER || pChar->HammerHitDisabled())
		return false;

	const CNetObj_PlayerInput *pInput = pChar->LatestInput();
	if(!pInput)
		return false;

	vec2 Direction = normalize(vec2(pInput->m_TargetX, pInput->m_TargetY));
	if(Direction.x == 0.0f && Direction.y == 0.0f)
		Direction = vec2(0.0f, -1.0f);

	const float ProximityRadius = pChar->GetProximityRadius();
	HitPos = pChar->GetPos() + Direction * ProximityRadius * 0.75f;
	HitRadius = ProximityRadius * 0.5f;
	return true;
}

int CGameClient::FindPotentialHammerHitTargets(CCharacter *pChar, vec2 HitPos, float HitRadius, int *pTargetIds, int MaxTargetIds)
{
	if(!pChar || !pTargetIds || MaxTargetIds <= 0)
		return 0;

	CEntity *apEnts[MAX_CLIENTS];
	const int Num = pChar->GameWorld()->FindEntities(HitPos, HitRadius, apEnts, MAX_CLIENTS, CGameWorld::ENTTYPE_CHARACTER);

	int NumTargets = 0;
	for(int i = 0; i < Num && NumTargets < MaxTargetIds; ++i)
	{
		CCharacter *pTarget = static_cast<CCharacter *>(apEnts[i]);
		if(!pTarget || pTarget == pChar)
			continue;

		const int TargetId = pTarget->GetCid();
		if(TargetId < 0 || TargetId >= MAX_CLIENTS || !pChar->CanCollide(TargetId))
			continue;

		pTargetIds[NumTargets++] = TargetId;
	}

	return NumTargets;
}

int CGameClient::HammerHitConnectionFilter() const
{
	const int ActiveConnection = g_Config.m_ClDummy;
	if(!Client()->DummyConnected())
		return ActiveConnection;
	const int ActiveClientId = m_aLocalIds[ActiveConnection];
	const int OtherClientId = m_aLocalIds[ActiveConnection ^ 1];
	const bool SharedObservationTeam = ActiveClientId >= 0 && ActiveClientId < MAX_CLIENTS &&
					   OtherClientId >= 0 && OtherClientId < MAX_CLIENTS && m_Teams.CanCollide(ActiveClientId, OtherClientId);
	return SharedObservationTeam ? CQmHammerHitTracker::ANY_CONNECTION : ActiveConnection;
}

void CGameClient::HandleConfirmedHammerHit(const SQmHammerHitRecord &Hit)
{
	const bool Online = Client()->State() == IClient::STATE_ONLINE;
	if(Online)
		HandleHammerSkinSwap(Hit);
	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		if(Hit.m_AttackerId == m_aLocalIds[Dummy])
			m_aConfirmedHammerHitEvent[Dummy] = true;
		if(!Online || !g_Config.m_QmRandomEmoteOnHit || Hit.m_TargetId != m_aLocalIds[Dummy] || Hit.m_AttackerId < 0 || Hit.m_AttackerId == Hit.m_TargetId)
			continue;
		if(Dummy == 1 && !Client()->DummyConnected())
			continue;
		if(Hit.m_SnapshotTick == m_aLastRandomEmoteHammerHitTick[Dummy])
			continue;
		m_aLastRandomEmoteHammerHitTick[Dummy] = Hit.m_SnapshotTick;
		CNetMsg_Cl_Emoticon Msg;
		Msg.m_Emoticon = rand() % NUM_EMOTICONS;
		Client()->SendPackMsg(Dummy == 0 ? IClient::CONN_MAIN : IClient::CONN_DUMMY, &Msg, MSGFLAG_VITAL);
	}
}

void CGameClient::HandleHammerSkinSwap(const SQmHammerHitRecord &Hit)
{
	if(!g_Config.m_QmHammerSwapSkin || Hit.m_AttackerId < 0 || Hit.m_TargetId < 0 || Hit.m_TargetId >= MAX_CLIENTS)
		return;

	int TeeIndex = -1;
	if(Hit.m_AttackerId == m_aLocalIds[0])
		TeeIndex = 0;
	else if(Hit.m_AttackerId == m_aLocalIds[1])
		TeeIndex = 1;
	if(TeeIndex < 0 || Hit.m_SnapshotTick == m_aLastHammerSkinSwapHitTick[TeeIndex])
		return;

	const CClientData &TargetClient = m_aClients[Hit.m_TargetId];
	if(!TargetClient.m_Active)
		return;
	m_aLastHammerSkinSwapHitTick[TeeIndex] = Hit.m_SnapshotTick;

	bool Changed = false;
	if(Client()->IsSixup())
	{
		const int SourceConnection = std::clamp(Hit.m_Connection, 0, NUM_DUMMIES - 1);
		const CClientData::CSixup &TargetSkin = TargetClient.m_aSixup[SourceConnection];
		if(TargetSkin.m_aaSkinPartNames[protocol7::SKINPART_BODY][0] == '\0')
			return;

		for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
		{
			if(str_comp(CSkins7::ms_apSkinVariables[TeeIndex][Part], TargetSkin.m_aaSkinPartNames[Part]) != 0)
			{
				str_copy(CSkins7::ms_apSkinVariables[TeeIndex][Part], TargetSkin.m_aaSkinPartNames[Part], protocol7::MAX_SKIN_ARRAY_SIZE);
				Changed = true;
			}
			if(*CSkins7::ms_apUCCVariables[TeeIndex][Part] != TargetSkin.m_aUseCustomColors[Part])
			{
				*CSkins7::ms_apUCCVariables[TeeIndex][Part] = TargetSkin.m_aUseCustomColors[Part];
				Changed = true;
			}
			if(static_cast<int>(*CSkins7::ms_apColorVariables[TeeIndex][Part]) != TargetSkin.m_aSkinPartColors[Part])
			{
				*CSkins7::ms_apColorVariables[TeeIndex][Part] = TargetSkin.m_aSkinPartColors[Part];
				Changed = true;
			}
		}

		if(Changed)
		{
			if(TeeIndex == 1)
				SendDummyInfo(false);
			else
				SendInfo(false);
		}
		return;
	}

	const CSkins::CSkinContainer *pTargetSkin = m_Skins.FindContainerOrNullptr(TargetClient.m_aSkinName);
	if(pTargetSkin == nullptr)
		return;
	const char *pTargetSkinName = pTargetSkin->Name();

	if(TeeIndex == 1)
	{
		if(str_comp(g_Config.m_ClDummySkin, pTargetSkinName) != 0)
		{
			str_copy(g_Config.m_ClDummySkin, pTargetSkinName, sizeof(g_Config.m_ClDummySkin));
			Changed = true;
		}
		if(TargetClient.m_UseCustomColor)
		{
			if(g_Config.m_ClDummyUseCustomColor != 1)
			{
				g_Config.m_ClDummyUseCustomColor = 1;
				Changed = true;
			}
			if(static_cast<int>(g_Config.m_ClDummyColorBody) != TargetClient.m_ColorBody)
			{
				g_Config.m_ClDummyColorBody = TargetClient.m_ColorBody;
				Changed = true;
			}
			if(static_cast<int>(g_Config.m_ClDummyColorFeet) != TargetClient.m_ColorFeet)
			{
				g_Config.m_ClDummyColorFeet = TargetClient.m_ColorFeet;
				Changed = true;
			}
		}
		else if(g_Config.m_ClDummyUseCustomColor != 0)
		{
			g_Config.m_ClDummyUseCustomColor = 0;
			Changed = true;
		}

		if(Changed)
			SendDummyInfo(false);
	}
	else
	{
		if(str_comp(g_Config.m_ClPlayerSkin, pTargetSkinName) != 0)
		{
			str_copy(g_Config.m_ClPlayerSkin, pTargetSkinName, sizeof(g_Config.m_ClPlayerSkin));
			Changed = true;
		}
		if(TargetClient.m_UseCustomColor)
		{
			if(g_Config.m_ClPlayerUseCustomColor != 1)
			{
				g_Config.m_ClPlayerUseCustomColor = 1;
				Changed = true;
			}
			if(static_cast<int>(g_Config.m_ClPlayerColorBody) != TargetClient.m_ColorBody)
			{
				g_Config.m_ClPlayerColorBody = TargetClient.m_ColorBody;
				Changed = true;
			}
			if(static_cast<int>(g_Config.m_ClPlayerColorFeet) != TargetClient.m_ColorFeet)
			{
				g_Config.m_ClPlayerColorFeet = TargetClient.m_ColorFeet;
				Changed = true;
			}
		}
		else if(g_Config.m_ClPlayerUseCustomColor != 0)
		{
			g_Config.m_ClPlayerUseCustomColor = 0;
			Changed = true;
		}

		if(Changed)
			SendInfo(false);
	}
}

void CGameClient::HandleRandomGrenadeEmoteOnHit(CCharacter *pLocalChar, int DummyIndex)
{
	if(!g_Config.m_QmRandomEmoteOnHit || !pLocalChar)
		return;
	if(DummyIndex != 0 && !Client()->DummyConnected())
		return;

	const int LocalId = pLocalChar->GetCid();
	int Conn = DummyIndex == 0 ? IClient::CONN_MAIN : IClient::CONN_DUMMY;
	if(LocalId == m_Snap.m_LocalClientId)
		Conn = g_Config.m_ClDummy;
	else if(LocalId == m_PredictedDummyId)
		Conn = !g_Config.m_ClDummy;

	bool GrenadeTriggered = false;
	const int DamageTick = pLocalChar->GetLastDamageTick();
	if(DamageTick > 0 && DamageTick != m_aLastRandomEmoteDamageTick[DummyIndex])
	{
		m_aLastRandomEmoteDamageTick[DummyIndex] = DamageTick;
		const int From = pLocalChar->GetLastDamageFrom();
		if(pLocalChar->GetLastDamageWeapon() == WEAPON_GRENADE && From >= 0 && From != LocalId)
			GrenadeTriggered = true;
	}

	if(GrenadeTriggered)
	{
		const int Emote = rand() % NUM_EMOTICONS;
		CNetMsg_Cl_Emoticon Msg;
		Msg.m_Emoticon = Emote;
		Client()->SendPackMsg(Conn, &Msg, MSGFLAG_VITAL);
	}
}

void CGameClient::ApplyPreInputs(int Tick, bool Direct, CGameWorld &GameWorld)
{
	if(!g_Config.m_ClAntiPingPreInput)
		return;

	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(CCharacter *pChar = GameWorld.GetCharacterById(ClientId))
		{
			if(ClientId == m_aLocalIds[0] || (Client()->DummyConnected() && ClientId == m_aLocalIds[1]))
				continue;

			const CNetMsg_Sv_PreInput PreInput = m_aClients[ClientId].m_aPreInputs[Tick % 200];
			if(PreInput.m_IntendedTick != Tick)
				continue;

			//convert preinput to input
			CNetObj_PlayerInput Input = {0};
			Input.m_Direction = PreInput.m_Direction;
			Input.m_TargetX = PreInput.m_TargetX;
			Input.m_TargetY = PreInput.m_TargetY;
			Input.m_Jump = PreInput.m_Jump;
			Input.m_Fire = PreInput.m_Fire;
			Input.m_Hook = PreInput.m_Hook;
			Input.m_WantedWeapon = PreInput.m_WantedWeapon;
			Input.m_NextWeapon = PreInput.m_NextWeapon;
			Input.m_PrevWeapon = PreInput.m_PrevWeapon;

			if(Direct)
			{
				pChar->OnDirectInput(&Input);
			}
			else
			{
				pChar->OnPredictedInput(&Input);
			}
		}
	}
}

void CGameClient::OnPredict()
{
	if(m_PredictedTick == PREDICTION_SNAPSHOT_UNAVAILABLE && !m_GameWorld.GetCharacterById(m_Snap.m_LocalClientId))
		return;

	UpdateQmAxiomPrediction();
	CQmAxiomQuadTimeScope QuadTime(m_Collision, Client()->GameTick(g_Config.m_ClDummy), Client()->GameTickSpeed());
	// store the previous values so we can detect prediction errors
	CCharacterCore BeforePrevChar = m_PredictedPrevChar;
	CCharacterCore BeforeChar = m_PredictedChar;

	// 快速练习是平行世界：全服暂停不冻结练习，先由练习预测接管渲染。
	// 服务器侧本地角色死亡/短暂失活时也必须继续推进分支，不能先被快照门挡掉。
	if(m_FastPractice.Enabled() && m_FastPractice.OverridePredict())
		return;

	// we can't predict without our own id or own character
	if(m_Snap.m_LocalClientId == -1 || !m_Snap.m_aCharacters[m_Snap.m_LocalClientId].m_Active)
		return;

	// don't predict anything if we are paused
	if(m_Snap.m_pGameInfoObj && m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED)
	{
		if(m_Snap.m_pLocalCharacter)
		{
			m_PredictedChar.Read(m_Snap.m_pLocalCharacter);
			m_PredictedChar.m_ActiveWeapon = m_Snap.m_pLocalCharacter->m_Weapon;
		}
		if(m_Snap.m_pLocalPrevCharacter)
		{
			m_PredictedPrevChar.Read(m_Snap.m_pLocalPrevCharacter);
			m_PredictedPrevChar.m_ActiveWeapon = m_Snap.m_pLocalPrevCharacter->m_Weapon;
		}
		return;
	}

	vec2 aBeforeRender[MAX_CLIENTS];
	for(int i = 0; i < MAX_CLIENTS; i++)
		aBeforeRender[i] = GetSmoothPos(i);

	// init
	bool Dummy = g_Config.m_ClDummy ^ m_IsDummySwapping;

	// PredictedEvents are only handled in predicted world, so update them here
	try
	{
		m_GameWorld.m_PredictedEvents = m_PredictedWorld.m_PredictedEvents;
	}
	catch(...)
	{
		return;
	}
	if(!m_PredictedWorld.CopyWorld(&m_GameWorld))
		return;

	// don't predict inactive players, or entities from other teams
	for(int i = 0; i < MAX_CLIENTS; i++)
		if(CCharacter *pChar = m_PredictedWorld.GetCharacterById(i))
			if((!m_Snap.m_aCharacters[i].m_Active && pChar->m_SnapTicks > 10) || IsOtherTeam(i))
				pChar->Destroy();

	CProjectile *pProjNext = nullptr;
	for(CProjectile *pProj = (CProjectile *)m_PredictedWorld.FindFirst(CGameWorld::ENTTYPE_PROJECTILE); pProj; pProj = pProjNext)
	{
		pProjNext = (CProjectile *)pProj->TypeNext();
		if(IsOtherTeam(pProj->GetOwner()))
		{
			pProj->Destroy();
		}
	}

	CCharacter *pLocalChar = m_PredictedWorld.GetCharacterById(m_Snap.m_LocalClientId);
	if(!pLocalChar)
		return;
	CCharacter *pDummyChar = nullptr;
	if(PredictDummy())
		pDummyChar = m_PredictedWorld.GetCharacterById(m_aLocalIds[!g_Config.m_ClDummy]);

	bool RealPredTick = false;
	// predict
	// prediction actually happens here

	const float FastInputOffsetTicks = EffectiveFastInputOffsetTicks(this);
	const int FastInputTicks = FastInputPredictionTicks(FastInputOffsetTicks);
	const bool FastInputOthers = EffectiveFastInputOthers(this);
	const int FastInputTicksOthers = FastInputOthers ? FastInputTicks : 0;

	int FinalTickRegular = Client()->PredGameTick(g_Config.m_ClDummy); // The vanilla final tick disregarding fast input
	int FinalTickSelf = FinalTickRegular + FastInputTicks; // the final tick for just our local tee
	int FinalTickOthers = FinalTickRegular + FastInputTicksOthers; // the final tick for all other tees

	int LocalTee = g_Config.m_ClDummy ^ m_IsDummySwapping;
	int DummyTee = LocalTee ^ 1;

	for(int Tick = Client()->GameTick(g_Config.m_ClDummy) + 1; Tick <= FinalTickSelf; Tick++)
	{
		m_Collision.SetQmAxiomQuadTick(Tick, Client()->GameTickSpeed());
		// fetch the previous characters
		if(Tick == FinalTickSelf)
		{
			if(!m_PrevPredictedWorld.CopyWorld(&m_PredictedWorld))
				return;
			m_PredictedPrevChar = pLocalChar->GetCore();
			m_aClients[m_Snap.m_LocalClientId].m_PrevPredicted = pLocalChar->GetCore();
		}
		if(Tick == FinalTickOthers)
		{
			for(int i = 0; i < MAX_CLIENTS; i++)
				if(CCharacter *pChar = m_PredictedWorld.GetCharacterById(i))
					m_aClients[i].m_PrevPredicted = pChar->GetCore();
		}

		if(Tick == Client()->PredGameTick(g_Config.m_ClDummy))
		{
			m_PredictedPrevChar = pLocalChar->GetCore();
			m_aClients[m_Snap.m_LocalClientId].m_PrevPredicted = pLocalChar->GetCore();

			if(pDummyChar)
				m_aClients[m_aLocalIds[!g_Config.m_ClDummy]].m_PrevPredicted = pDummyChar->GetCore();
		}

		if(Tick == FinalTickRegular)
			if(!m_PrevRegularPredictedWorld.CopyWorldClean(&m_PredictedWorld))
				return;

		// optionally allow some movement in freeze by not predicting freeze the last one to two ticks
		if(g_Config.m_ClPredictFreeze == 2 && Client()->PredGameTick(g_Config.m_ClDummy) - 1 - Client()->PredGameTick(g_Config.m_ClDummy) % 2 <= Tick)
			pLocalChar->m_CanMoveInFreeze = true;

		// apply inputs and tick
		CNetObj_PlayerInput *pInputData = (CNetObj_PlayerInput *)Client()->GetInput(Tick, m_IsDummySwapping);
		CNetObj_PlayerInput *pDummyInputData = !pDummyChar ? nullptr : (CNetObj_PlayerInput *)Client()->GetInput(Tick, m_IsDummySwapping ^ 1);
		CNetObj_PlayerInput DummyFastInput = {};
		bool DummyFirst = pInputData && pDummyInputData && pDummyChar->GetCid() < pLocalChar->GetCid();

		if(m_TClient.IsFastInputActive() && Tick > FinalTickRegular)
		{
			pInputData = &m_Controls.m_aFastInput[LocalTee];
			if(GetDummyFastInput(DummyFastInput, pDummyInputData, pDummyChar, LocalTee, DummyTee))
				pDummyInputData = &DummyFastInput;
		}

		// Disable predicted events during fast input overrun ticks because these ticks are not real.
		bool TempPredEventState = m_PredictedWorld.m_WorldConfig.m_PredictEvents;
		if(Tick > FinalTickRegular)
			m_PredictedWorld.m_WorldConfig.m_PredictEvents = false;
		if(DummyFirst)
			pDummyChar->OnDirectInput(pDummyInputData);
		if(pInputData)
			pLocalChar->OnDirectInput(pInputData);
		if(pDummyInputData && !DummyFirst)
			pDummyChar->OnDirectInput(pDummyInputData);

		ApplyPreInputs(Tick, true, m_PredictedWorld);

		m_PredictedWorld.m_GameTick = Tick;
		if(pInputData)
			pLocalChar->OnPredictedInput(pInputData);
		if(pDummyInputData)
			pDummyChar->OnPredictedInput(pDummyInputData);

		ApplyPreInputs(Tick, false, m_PredictedWorld);

		m_PredictedWorld.Tick();
		m_PredictedWorld.m_WorldConfig.m_PredictEvents = TempPredEventState;
		if(Tick <= FinalTickRegular)
		{
			HandleRandomGrenadeEmoteOnHit(pLocalChar, 0);
			if(pDummyChar)
				HandleRandomGrenadeEmoteOnHit(pDummyChar, 1);
		}

		// fetch the current characters
		if(Tick == FinalTickSelf)
		{
			m_PredictedChar = pLocalChar->GetCore();
			m_aClients[m_Snap.m_LocalClientId].m_Predicted = pLocalChar->GetCore();
		}
		if(Tick == FinalTickOthers)
		{
			for(int i = 0; i < MAX_CLIENTS; i++)
				if(CCharacter *pChar = m_PredictedWorld.GetCharacterById(i))
					m_aClients[i].m_Predicted = pChar->GetCore();
		}
		if(Tick == Client()->PredGameTick(g_Config.m_ClDummy))
		{
			m_PredictedChar = pLocalChar->GetCore();
			m_aClients[m_Snap.m_LocalClientId].m_Predicted = pLocalChar->GetCore();

			if(pDummyChar)
				m_aClients[m_aLocalIds[!g_Config.m_ClDummy]].m_Predicted = pDummyChar->GetCore();
		}

		for(int i = 0; i < MAX_CLIENTS; i++)
			if(CCharacter *pChar = m_PredictedWorld.GetCharacterById(i))
			{
				m_aClients[i].m_aPredPos[Tick % 200] = pChar->Core()->m_Pos;
				m_aClients[i].m_aPredTick[Tick % 200] = Tick;
			}

		// check if we want to trigger effects
		if(Tick > m_aLastNewPredictedTick[Dummy] && (Tick <= FinalTickRegular))
		{
			m_aLastNewPredictedTick[Dummy] = Tick;
			m_NewPredictedTick = true;
			RealPredTick = true;
			vec2 Pos = pLocalChar->Core()->m_Pos;
			int Events = pLocalChar->Core()->m_TriggeredEvents;

			if(g_Config.m_ClPredict && m_PredictedWorld.m_WorldConfig.m_PredictEvents && !m_SuppressEvents && !Client()->IsSixup())
				if(Events & COREEVENT_AIR_JUMP)
				{
					m_aLastPredictedAirJumpTick[Dummy] = Tick;
					m_Effects.AirJump(Pos, 1.0f, 1.0f);
				}
			if(g_Config.m_SndGame && !m_SuppressEvents)
			{
				// QmClient: 这些本地角色核心事件声音在预测侧立即播放，
				// 必须同时登记已处理屏障事件，否则快照确认路径会因为
				// 找不到匹配记录而把同一服务端声音再播一次（双重声音）。
				if(Events & COREEVENT_GROUND_JUMP)
				{
					if(GetQmFocusModeDecisions().m_AirJump.m_PlaySound)
					{
						m_Sounds.PlayAndRecord(CSounds::CHN_WORLD, SOUND_PLAYER_JUMP, 1.0f, Pos);
						m_PredictedWorld.CreateHandledPredictedSound(Pos, SOUND_PLAYER_JUMP, pLocalChar->GetCid());
					}
				}
				if(Events & COREEVENT_HOOK_ATTACH_GROUND)
				{
					m_Sounds.PlayAndRecord(CSounds::CHN_WORLD, SOUND_HOOK_ATTACH_GROUND, 1.0f, Pos);
					m_PredictedWorld.CreateHandledPredictedSound(Pos, SOUND_HOOK_ATTACH_GROUND, pLocalChar->GetCid());
				}
				if(Events & COREEVENT_HOOK_HIT_NOHOOK)
				{
					m_Sounds.PlayAndRecord(CSounds::CHN_WORLD, SOUND_HOOK_NOATTACH, 1.0f, Pos);
					m_PredictedWorld.CreateHandledPredictedSound(Pos, SOUND_HOOK_NOATTACH, pLocalChar->GetCid());
				}
				if(Events & COREEVENT_HOOK_ATTACH_PLAYER)
				{
					m_PredictedWorld.CreatePredictedSound(Pos, SOUND_HOOK_ATTACH_PLAYER, pLocalChar->GetCid());
				}
			}
		}

		// check if we want to trigger predicted airjump for dummy
		if(AntiPingPlayers() && pDummyChar && Tick > m_aLastNewPredictedTick[!Dummy] && Tick <= FinalTickRegular)
		{
			m_aLastNewPredictedTick[!Dummy] = Tick;
			vec2 Pos = pDummyChar->Core()->m_Pos;
			int Events = pDummyChar->Core()->m_TriggeredEvents;
			if(g_Config.m_ClPredict && m_PredictedWorld.m_WorldConfig.m_PredictEvents && !m_SuppressEvents && !Client()->IsSixup())
				if(Events & COREEVENT_AIR_JUMP)
				{
					m_aLastPredictedAirJumpTick[!Dummy] = Tick;
					m_Effects.AirJump(Pos, OtherTeamAlpha(pDummyChar->GetCid()), 1.0f);
				}
		}

		if(!QmFinishRegularPredictionTick(m_PredictedWorld, m_RegularPredictedWorld, FinalTickRegular,
			   [this](int EventTick) { HandlePredictedEvents(EventTick); }))
			return;
		if(Tick == FinalTickRegular)
		{
			for(int i = 0; i < MAX_CLIENTS; i++)
				if(CCharacter *pChar = m_PredictedWorld.GetCharacterById(i))
					m_aClients[i].m_RegularPredicted = pChar->GetCore();
		}
	}

	if(FastInputTicks > 0)
		if(!m_PredictedWorld.CopyWorld(&m_RegularPredictedWorld))
			return;

	if(g_Config.m_QmRemoveAnti)
	{
		if(!m_ExtraPredictedWorld.CopyWorldClean(&m_PredictedWorld))
			return;

		// Remove other tees to reduce lag and because they aren't really important in this case
		for(int i = 0; i < MAX_CLIENTS; i++)
			if(i != m_Snap.m_LocalClientId)
				if(CCharacter *pDelChar = m_ExtraPredictedWorld.GetCharacterById(i))
					pDelChar->Destroy();

		CCharacter *pExtraChar = m_ExtraPredictedWorld.GetCharacterById(m_Snap.m_LocalClientId);
		if(pExtraChar)
		{
			bool Unfrozen = false;
			bool Frozen = false;
			for(int i = 0; i < g_Config.m_QmUnfreezeLagDelayTicks; i++)
			{
				if(!pExtraChar)
					continue;

				if(Frozen && pExtraChar->m_AliveAccumulation > 0)
					Unfrozen = true;

				if(pExtraChar->m_AliveAccumulation < 0)
					Frozen = true;

				if(!Unfrozen)
				{
					m_ExtraPredictedWorld.m_GameTick++;
					m_ExtraPredictedWorld.Tick();
				}
				else
				{
					pExtraChar->m_AliveAccumulation = std::max(pExtraChar->m_AliveAccumulation, 1);
					pExtraChar->m_AliveAccumulation = std::min(pExtraChar->m_AliveAccumulation + 1, g_Config.m_QmUnfreezeLagDelayTicks);
				}
			}
		}

		// Extra 世界只用于反卡位置校正，不应再次消费正式预测世界的可见事件。
		// 正式预测循环已经按真实 tick 处理过事件；额外推进产生的事件直接丢弃。
		m_ExtraPredictedWorld.m_PredictedEvents.clear();
	}

	// detect mispredictions of other players and make corrections smoother when possible
	if(g_Config.m_ClAntiPingSmooth &&
		Predict() && AntiPingPlayers() &&
		m_NewTick && m_PredictedTick >= MIN_TICK &&
		absolute(m_PredictedTick - Client()->PredGameTick(g_Config.m_ClDummy)) <= 1 &&
		absolute(Client()->GameTick(g_Config.m_ClDummy) - Client()->PrevGameTick(g_Config.m_ClDummy)) <= 2)
	{
		int PredTime = std::clamp(Client()->GetPredictionTime(), 0, 800);
		float SmoothPace = 4 - 1.5f * PredTime / 800.f; // smoothing pace (a lower value will make the smoothing quicker)
		int64_t Len = 1000 * PredTime * SmoothPace;

		for(int i = 0; i < MAX_CLIENTS; i++)
		{
			if(!m_Snap.m_aCharacters[i].m_Active || i == m_Snap.m_LocalClientId || !m_aLastActive[i])
				continue;
			vec2 NewPos = m_aClients[i].m_Predicted.m_Pos;
			vec2 PredErr = (m_aLastPos[i] - NewPos) / (float)minimum(Client()->GetPredictionTime(), 200);
			if(in_range(length(PredErr), 0.05f, 5.f))
			{
				vec2 PredPos = mix(m_aClients[i].m_PrevPredicted.m_Pos, m_aClients[i].m_Predicted.m_Pos, Client()->PredIntraGameTick(g_Config.m_ClDummy));
				vec2 CurPos = mix(
					vec2(m_Snap.m_aCharacters[i].m_Prev.m_X, m_Snap.m_aCharacters[i].m_Prev.m_Y),
					vec2(m_Snap.m_aCharacters[i].m_Cur.m_X, m_Snap.m_aCharacters[i].m_Cur.m_Y),
					Client()->IntraGameTick(g_Config.m_ClDummy));
				vec2 RenderDiff = PredPos - aBeforeRender[i];
				vec2 PredDiff = PredPos - CurPos;

				float aMixAmount[2];
				for(int j = 0; j < 2; j++)
				{
					aMixAmount[j] = 1.0f;
					if(absolute(PredErr[j]) > 0.05f)
					{
						aMixAmount[j] = 0.0f;
						if(absolute(RenderDiff[j]) > 0.01f)
						{
							aMixAmount[j] = 1.f - std::clamp(RenderDiff[j] / PredDiff[j], 0.f, 1.f);
							aMixAmount[j] = 1.f - std::pow(1.f - aMixAmount[j], 1 / 1.2f);
						}
					}
					int64_t TimePassed = time_get() - m_aClients[i].m_aSmoothStart[j];
					if(in_range(TimePassed, (int64_t)0, Len - 1))
						aMixAmount[j] = minimum(aMixAmount[j], (float)(TimePassed / (double)Len));
				}
				for(int j = 0; j < 2; j++)
					if(absolute(RenderDiff[j]) < 0.01f && absolute(PredDiff[j]) < 0.01f && absolute(m_aClients[i].m_PrevPredicted.m_Pos[j] - m_aClients[i].m_Predicted.m_Pos[j]) < 0.01f && aMixAmount[j] > aMixAmount[j ^ 1])
						aMixAmount[j] = aMixAmount[j ^ 1];
				for(int j = 0; j < 2; j++)
				{
					int64_t Remaining = minimum((1.f - aMixAmount[j]) * Len, minimum(time_freq() * 0.700f, (1.f - aMixAmount[j ^ 1]) * Len + time_freq() * 0.300f)); // don't smooth for longer than 700ms, or more than 300ms longer along one axis than the other axis
					int64_t Start = time_get() - (Len - Remaining);
					if(!in_range(Start + Len, m_aClients[i].m_aSmoothStart[j], m_aClients[i].m_aSmoothStart[j] + Len))
					{
						m_aClients[i].m_aSmoothStart[j] = Start;
						m_aClients[i].m_aSmoothLen[j] = Len;
					}
				}
			}
		}
	}

	// TClient
	// New antiping smoothing
	CCharacter *pSmoothLocalChar = m_PredSmoothingWorld.GetCharacterById(m_Snap.m_LocalClientId);
	if(g_Config.m_QmAntiPingImproved &&
		Predict() && AntiPingPlayers() &&
		pSmoothLocalChar &&
		RealPredTick && m_PredictedTick >= MIN_TICK)
	{
		int PredTime = std::clamp(Client()->GetPredictionTime(), 0, 8000); // Milliseconds for some reason?? TODO: Use more precision
		const int PredEndTick = FinalTickRegular;
		const int SmoothTick = PredEndTick;
		m_Collision.SetQmAxiomQuadTick(SmoothTick, Client()->GameTickSpeed());

		// Nightmare: in order to get 100% accurate comparison to detect mispredictions we must
		// tick the PREVIOUS predicted world with our CURRENT predicted inputs
		CCharacter *pSmoothDummyChar = 0;
		CCharacter *pPredDummyChar = 0;
		if(PredictDummy())
		{
			pSmoothDummyChar = m_PredSmoothingWorld.GetCharacterById(m_PredictedDummyId);
			pPredDummyChar = m_PredictedWorld.GetCharacterById(m_PredictedDummyId);
		}
		CNetObj_PlayerInput *pInputData = m_PredictedWorld.GetCharacterById(m_Snap.m_LocalClientId)->LatestInput();
		CNetObj_PlayerInput *pDummyInputData = !pPredDummyChar ? 0 : m_PredictedWorld.GetCharacterById(m_PredictedDummyId)->LatestInput();
		bool DummyFirst = pSmoothLocalChar && pSmoothDummyChar && pSmoothDummyChar->GetCid() < pSmoothLocalChar->GetCid();
		if(DummyFirst && pSmoothDummyChar && pDummyInputData)
			pSmoothDummyChar->OnDirectInput(pDummyInputData);

		if(pInputData && pSmoothLocalChar)
			pSmoothLocalChar->OnDirectInput(pInputData);

		if(!DummyFirst && pSmoothDummyChar && pDummyInputData)
			pSmoothDummyChar->OnDirectInput(pDummyInputData);

		ApplyPreInputs(SmoothTick, true, m_PredSmoothingWorld);
		m_PredSmoothingWorld.m_GameTick = SmoothTick;

		if(pInputData && pSmoothLocalChar)
			pSmoothLocalChar->OnPredictedInput(pInputData);

		if(pDummyInputData && pSmoothDummyChar)
			pSmoothDummyChar->OnPredictedInput(pDummyInputData);
		ApplyPreInputs(SmoothTick, false, m_PredSmoothingWorld);
		m_PredSmoothingWorld.Tick();

		for(int i = 0; i < MAX_CLIENTS; i++)
		{
			if(!m_Snap.m_aCharacters[i].m_Active || !m_aLastActive[i])
			{
				m_aClients[i].m_ValidAntipingSmooth = false;
				continue;
			}

			if(i == m_PredictedDummyId || i == m_Snap.m_LocalClientId)
			{
				m_aClients[i].m_PrevImprovedPredPos = m_aClients[i].m_PrevPredicted.m_Pos;
				m_aClients[i].m_ImprovedPredPos = m_aClients[i].m_Predicted.m_Pos;
				continue;
			}

			CCharacter *pChar = m_PredSmoothingWorld.GetCharacterById(i);
			if(!pChar)
				continue;

			vec2 PredPos = m_aClients[i].m_RegularPredicted.m_Pos;

			vec2 PrevPredPos = pChar->GetCore().m_Pos;

			// Cursed hack to get the game tick consistently
			int GameTick = Client()->GameTick(g_Config.m_ClDummy) + (int)Client()->IntraGameTick(g_Config.m_ClDummy);
			static int s_PrevGameTick = 0;
			if(s_PrevGameTick == GameTick)
				GameTick++;
			s_PrevGameTick = Client()->GameTick(g_Config.m_ClDummy) + (int)Client()->IntraGameTick(g_Config.m_ClDummy);

			vec2 ServerPos = m_aClients[i].m_aPredPos[GameTick % 200];
			vec2 PrevServerPos = m_aClients[i].m_aPredPos[(GameTick - 1) % 200];

			vec2 PredDir = normalize(PredPos - ServerPos);
			vec2 LastDir = normalize(PrevPredPos - ServerPos);

			vec2 MaxPos = vec2(0, 0);
			vec2 MinPos = vec2(0, 0);
			bool FoundBoundingBox = false;
			// Get a bounding box for our final prediction position to minimize going through walls
			for(int Tick = GameTick - 1; Tick <= PredEndTick; Tick++)
			{
				if(m_aClients[i].m_aPredTick[Tick % 200] != Tick)
					continue;
				vec2 Pos = m_aClients[i].m_aPredPos[Tick % 200];
				if(!FoundBoundingBox)
				{
					MaxPos = Pos;
					MinPos = Pos;
					FoundBoundingBox = true;
				}
				else
				{
					MaxPos.x = std::max(Pos.x, MaxPos.x);
					MaxPos.y = std::max(Pos.y, MaxPos.y);
					MinPos.x = std::min(Pos.x, MinPos.x);
					MinPos.y = std::min(Pos.y, MinPos.y);
				}
			}
			int PredStartTick = GameTick;
			int HistoryStartTick = PredStartTick - (PredEndTick - PredStartTick);
			HistoryStartTick = std::max(1, HistoryStartTick);
			vec2 HistoryVector = vec2(0, 0);
			float HistoryDistance = 0.0f;
			int HistoryCount = 0;
			// Find the average history vector
			for(int Tick = HistoryStartTick; Tick <= PredStartTick; Tick++)
			{
				if(m_aClients[i].m_aPredTick[Tick % 200] != Tick || m_aClients[i].m_aPredTick[(Tick - 1) % 200] != Tick - 1)
					continue;
				vec2 DirVector = m_aClients[i].m_aPredPos[Tick % 200] - m_aClients[i].m_aPredPos[(Tick - 1) % 200];
				HistoryVector += DirVector;
				HistoryDistance += length(DirVector);
				HistoryCount++;
			}

			bool ValidRecentPositions = m_aClients[i].m_aPredTick[GameTick % 200] == GameTick && m_aClients[i].m_aPredTick[(GameTick - 1) % 200] == GameTick - 1;
			// Not enough history data.
			if(!ValidRecentPositions || !FoundBoundingBox || HistoryCount == 0 || HistoryDistance <= 0.0f || GameTick <= 0)
			{
				m_aClients[i].m_PrevImprovedPredPos = PrevPredPos;
				m_aClients[i].m_ImprovedPredPos = PredPos;
				m_aClients[i].m_ValidAntipingSmooth = false;
				continue;
			}

			HistoryVector = HistoryVector / HistoryCount;
			HistoryVector = normalize(HistoryVector);
			float Variance = 0.0f;
			// Find the variance over the history window
			if(length(HistoryVector) > 0.0f)
			{
				for(int Tick = HistoryStartTick; Tick <= PredStartTick; Tick++)
				{
					if(m_aClients[i].m_aPredTick[Tick % 200] != Tick || m_aClients[i].m_aPredTick[(Tick - 1) % 200] != Tick - 1)
						continue;
					vec2 DirVector = m_aClients[i].m_aPredPos[Tick % 200] - m_aClients[i].m_aPredPos[(Tick - 1) % 200];
					vec2 Diff = normalize(DirVector) - HistoryVector;
					Variance += dot(Diff, Diff);
				}
				Variance /= HistoryCount;
			}
			else
			{
				Variance = 0.0f;
			}
			float Sigma = 1.5f; // Can be adjusted
			float SigmaScale = length(PredPos - ServerPos) / HistoryDistance;
			if(SigmaScale > 0)
				Sigma /= SigmaScale;
			float TrustFactor = std::max(0.0f, 1.0f - (std::sqrt(Variance) / Sigma));
			vec2 TrustedVector = HistoryVector;

			// Detect mispredictions
			float Confidence = 1.0f;
			if(PredDir == vec2(0, 0))
			{
				Confidence = 1.0f;
			}
			else
			{
				Confidence = std::max(0.0f, dot(LastDir, PredDir));
				Confidence = std::pow(Confidence, 4.0f); // Can be adjusted
			}
			float Uncertainty = 1.0f - Confidence;
			float TickDuration = (float)1000 / (float)Client()->GameTickSpeed();

			// Manage uncertainty value
			float PredTimeScale = (float)g_Config.m_QmAntiPingUncertaintyScale / 100.0f;
			float TickSize = TickDuration / ((float)PredTime * PredTimeScale); // 20ms / PredTime
			float PrevConfidence = 1.0f - m_aClients[i].m_Uncertainty;
			float NewConfidence = PrevConfidence - Uncertainty + TickSize;
			float MinConfidence = g_Config.m_QmAntiPingNegativeBuffer ? -1.0f : 0.0f;
			NewConfidence = std::clamp(NewConfidence, MinConfidence, 1.0f); // A certain about of "negative buffer" is allowed
			m_aClients[i].m_Uncertainty = 1.0f - NewConfidence;
			NewConfidence = std::max(0.0f, NewConfidence);

			// Decompose prediction vector into 2 components based on the trusted vector
			vec2 PredVector = PredPos - ServerPos;
			vec2 Forward = normalize(TrustedVector);
			float DotPf = std::max(0.0f, dot(normalize(PredVector), Forward));
			vec2 ConfidenceParallel = Forward * DotPf * length(PredVector);
			if(DotPf == 0.0f)
				ConfidenceParallel = vec2(0, 0);
			vec2 ConfidencePerp = PredVector - ConfidenceParallel;

			if(!g_Config.m_QmAntiPingStableDirection)
				TrustFactor = 0.0f;

			vec2 ConfidenceVector = ConfidenceParallel * std::max(TrustFactor, NewConfidence) + ConfidencePerp * NewConfidence;

			// Minor safe guard against insane predictions
			if(length(ConfidenceVector) > HistoryDistance)
				ConfidenceVector = mix(normalize(ConfidenceVector) * HistoryDistance, ConfidenceVector, NewConfidence);

			vec2 ConfidencePos = ServerPos + ConfidenceVector;

			// Clamp final position to bounding box
			ConfidencePos.x = std::clamp(ConfidencePos.x, MinPos.x, MaxPos.x);
			ConfidencePos.y = std::clamp(ConfidencePos.y, MinPos.y, MaxPos.y);

			m_aClients[i].m_PrevImprovedPredPos = m_aClients[i].m_ImprovedPredPos;
			m_aClients[i].m_ImprovedPredPos = ConfidencePos;
			if(distance(ServerPos, PrevServerPos) > 600.0f || distance(m_aClients[i].m_PrevImprovedPredPos, m_aClients[i].m_ImprovedPredPos) > 600.0f)
			{
				m_aClients[i].m_PrevImprovedPredPos = m_aClients[i].m_ImprovedPredPos;
			}
			m_aClients[i].m_ValidAntipingSmooth = true;
		}
	}
	// Copy the current pred world so on the next tick we have the "previous" pred world to advance and test against
	if(m_NewPredictedTick && g_Config.m_QmAntiPingImproved)
		if(!m_PredSmoothingWorld.CopyWorldClean(&m_RegularPredictedWorld))
			return;

	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(m_Snap.m_aCharacters[i].m_Active)
		{
			if(m_NewPredictedTick)
			{
				m_aLastPos[i] = m_aClients[i].m_Predicted.m_Pos;
				m_aLastActive[i] = true;
			}
		}
		else
		{
			m_aLastActive[i] = false;
		}
	}

	if(g_Config.m_Debug && g_Config.m_ClPredict && FastInputTicks == 0 && m_PredictedTick == Client()->PredGameTick(g_Config.m_ClDummy))
	{
		CNetObj_CharacterCore Before = {0}, Now = {0}, BeforePrev = {0}, NowPrev = {0};
		BeforeChar.Write(&Before);
		BeforePrevChar.Write(&BeforePrev);
		m_PredictedChar.Write(&Now);
		m_PredictedPrevChar.Write(&NowPrev);

		if(mem_comp(&Before, &Now, sizeof(CNetObj_CharacterCore)) != 0)
		{
			log_trace("client", "prediction error");
			for(unsigned i = 0; i < sizeof(CNetObj_CharacterCore) / sizeof(int); i++)
			{
				if(((int *)&Before)[i] != ((int *)&Now)[i])
				{
					log_trace("client", "	%d %d %d (%d %d)", i, ((int *)&Before)[i], ((int *)&Now)[i], ((int *)&BeforePrev)[i], ((int *)&NowPrev)[i]);
				}
			}
		}
	}

	m_PredictedTick = FinalTickRegular;

	if(m_NewPredictedTick)
		m_Ghost.OnNewPredictedSnapshot();
}

void CGameClient::OnActivateEditor()
{
	OnRelease();
	m_QmImeManager.SetClientOwnership(false);
}

CGameClient::CClientStats::CClientStats()
{
	Reset();
}

bool CGameClient::ShouldUseServerControlledLocalSkin() const
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return false;

	const CServerInfo &ServerInfo = Client()->ServerInfo();

	const char *pServerInfoGameType = ServerInfo.m_aGameType;
	const char *pCommunityId = ServerInfo.m_aCommunityId;
	IServerBrowser *pServerBrowser = ServerBrowser();
	const NETADDR *pServerAddress = Client()->ServerAddress();
	const IServerBrowser::CServerEntry *pEntry = pServerBrowser != nullptr && pServerAddress != nullptr ? pServerBrowser->Find(*pServerAddress) : nullptr;
	if(pEntry != nullptr)
	{
		if(pServerInfoGameType[0] == '\0')
			pServerInfoGameType = pEntry->m_Info.m_aGameType;
		if(pEntry->m_Info.m_aCommunityId[0] != '\0')
			pCommunityId = pEntry->m_Info.m_aCommunityId;
	}
	if(m_ConnectServerInfo.has_value())
	{
		if(pServerInfoGameType[0] == '\0')
			pServerInfoGameType = m_ConnectServerInfo->m_aGameType;
		if(m_ConnectServerInfo->m_aCommunityId[0] != '\0' &&
			(pCommunityId[0] == '\0' || str_comp(pCommunityId, IServerBrowser::COMMUNITY_NONE) == 0))
			pCommunityId = m_ConnectServerInfo->m_aCommunityId;
	}

	const CCommunity *pCommunity = pServerBrowser != nullptr && pCommunityId[0] != '\0' ? pServerBrowser->Community(pCommunityId) : nullptr;
	return ::ShouldUseServerControlledLocalSkin(
		m_GameInfo.m_aGameType,
		pServerInfoGameType,
		pCommunityId,
		pCommunity != nullptr ? pCommunity->Name() : nullptr);
}

void CGameClient::CClientStats::Reset()
{
	m_JoinTick = 0;
	m_IngameTicks = 0;
	m_Active = false;

	std::fill(std::begin(m_aFragsWith), std::end(m_aFragsWith), 0);
	std::fill(std::begin(m_aDeathsFrom), std::end(m_aDeathsFrom), 0);
	m_Frags = 0;
	m_Deaths = 0;
	m_Suicides = 0;
	m_BestSpree = 0;
	m_CurrentSpree = 0;

	m_FlagGrabs = 0;
	m_FlagCaptures = 0;
}

int CGameClient::CClientData::LocalSkinConfigIndex() const
{
	if(m_pGameClient == nullptr)
	{
		return -1;
	}
	return ResolveLocalSkinConfigIndex(
		m_pGameClient->m_pClient->State() == IClient::STATE_DEMOPLAYBACK,
		m_ClientId,
		m_pGameClient->m_aLocalIds[0],
		m_pGameClient->m_aLocalIds[1]);
}

void CGameClient::CClientData::BuildLocalSkinDescriptor(CSkinDescriptor &SkinDescriptor, int Dummy) const
{
	if(Dummy < 0 || Dummy >= NUM_DUMMIES)
	{
		return;
	}

	CTranslationContext::CClientData &TranslatedClient = m_pGameClient->m_pClient->m_TranslationContext.m_aClients[ClientId()];
	const bool UseServerControlledSkin =
		m_pGameClient->m_pClient->State() == IClient::STATE_ONLINE && m_pGameClient->ShouldUseServerControlledLocalSkin();
	// 0.7 皮肤部件只有在 0.7 连接且服务器实际下发了部件时才可用；否则退回六部位皮肤。
	const EServerSkinProtocol Protocol = ResolveServerSkinProtocol(
		m_pGameClient->m_pClient->IsSixup(), UseServerControlledSkin, TranslatedClient.m_Active);
	if(Protocol == EServerSkinProtocol::SEVEN)
	{
		SkinDescriptor.m_Flags |= CSkinDescriptor::FLAG_SEVEN;
		for(int SkinDummy = 0; SkinDummy < NUM_DUMMIES; ++SkinDummy)
		{
			for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
			{
				str_copy(SkinDescriptor.m_aSixup[SkinDummy].m_aaSkinPartNames[Part], m_aSixup[Dummy].m_aaSkinPartNames[Part]);
			}
			SkinDescriptor.m_aSixup[SkinDummy].m_XmasHat = time_season() == ETimeSeason::XMAS;
			SkinDescriptor.m_aSixup[SkinDummy].m_BotDecoration = (TranslatedClient.m_PlayerFlags7 & protocol7::PLAYERFLAG_BOT) != 0;
		}
	}
	else if(Protocol == EServerSkinProtocol::SIX && m_Active)
	{
		SkinDescriptor.m_Flags |= CSkinDescriptor::FLAG_SIX;
		str_copy(SkinDescriptor.m_aSkinName, UseServerControlledSkin ? m_aSkinName : (Dummy ? g_Config.m_ClDummySkin : g_Config.m_ClPlayerSkin));
		NormalizeSixupSkinName(SkinDescriptor.m_aSkinName, sizeof(SkinDescriptor.m_aSkinName));
	}
}

void CGameClient::CClientData::UpdateSkinInfo()
{
	const CSkinDescriptor SkinDescriptor = ToSkinDescriptor();
	if(SkinDescriptor.m_Flags == 0)
	{
		return;
	}

	const auto &&ApplySkinProperties = [&]() {
		const int LocalDummy = LocalSkinConfigIndex();
		const bool UseServerControlledSkin = LocalDummy >= 0 && m_pGameClient->ShouldUseServerControlledLocalSkin();
		if(SkinDescriptor.m_Flags & CSkinDescriptor::FLAG_SIX)
		{
			if(UseServerControlledSkin)
			{
				m_pSkinInfo->TeeRenderInfo().ApplyColors(m_UseCustomColor, m_ColorBody, m_ColorFeet);
			}
			else if(LocalDummy >= 0)
			{
				m_pSkinInfo->TeeRenderInfo().ApplyColors(
					LocalDummy ? g_Config.m_ClDummyUseCustomColor : g_Config.m_ClPlayerUseCustomColor,
					LocalDummy ? g_Config.m_ClDummyColorBody : g_Config.m_ClPlayerColorBody,
					LocalDummy ? g_Config.m_ClDummyColorFeet : g_Config.m_ClPlayerColorFeet);
			}
			else
			{
				m_pSkinInfo->TeeRenderInfo().ApplyColors(m_UseCustomColor, m_ColorBody, m_ColorFeet);
			}
		}
		if(SkinDescriptor.m_Flags & CSkinDescriptor::FLAG_SEVEN)
		{
			for(int Dummy = 0; Dummy < NUM_DUMMIES; Dummy++)
			{
				const CClientData::CSixup &SixupData = m_aSixup[Dummy];
				CTeeRenderInfo::CSixup &SixupSkinInfo = m_pSkinInfo->TeeRenderInfo().m_aSixup[Dummy];
				for(int Part = 0; Part < protocol7::NUM_SKINPARTS; Part++)
				{
					if(UseServerControlledSkin)
					{
						m_pGameClient->m_Skins7.ApplyColorTo(SixupSkinInfo, m_aSixup[LocalDummy].m_aUseCustomColors[Part], m_aSixup[LocalDummy].m_aSkinPartColors[Part], Part);
					}
					else if(LocalDummy >= 0)
					{
						m_pGameClient->m_Skins7.ApplyColorTo(SixupSkinInfo, *CSkins7::ms_apUCCVariables[LocalDummy][Part], *CSkins7::ms_apColorVariables[LocalDummy][Part], Part);
					}
					else
					{
						m_pGameClient->m_Skins7.ApplyColorTo(SixupSkinInfo, SixupData.m_aUseCustomColors[Part], SixupData.m_aSkinPartColors[Part], Part);
					}
				}
				UpdateSkin7HatSprite(Dummy);
				UpdateSkin7BotDecoration(Dummy);
			}
		}
		m_pSkinInfo->TeeRenderInfo().m_Size = 64.0f;
	};

	if(m_pSkinInfo == nullptr)
	{
		CTeeRenderInfo TeeRenderInfo;
		m_pSkinInfo = m_pGameClient->CreateManagedTeeRenderInfo(TeeRenderInfo, SkinDescriptor);
		m_pSkinInfo->SetRefreshCallback([&]() { UpdateRenderInfo(); });
		ApplySkinProperties();
		m_pSkinInfo->m_RefreshCallback();
	}
	else if(m_pSkinInfo->SkinDescriptor() != SkinDescriptor)
	{
		m_pSkinInfo->m_SkinDescriptor = SkinDescriptor;
		m_pGameClient->RefreshSkin(m_pSkinInfo);
		ApplySkinProperties();
		m_pSkinInfo->m_RefreshCallback();
	}
	else
	{
		ApplySkinProperties();
		m_pSkinInfo->m_RefreshCallback();
	}
}

namespace
{
	void BuildDefaultSkinDescriptor(CSkinDescriptor &Out, unsigned SkinDescriptorFlags)
	{
		Out.Reset();
		Out.m_Flags = SkinDescriptorFlags;
		if(SkinDescriptorFlags & CSkinDescriptor::FLAG_SIX)
			str_copy(Out.m_aSkinName, "default");
		if(SkinDescriptorFlags & CSkinDescriptor::FLAG_SEVEN)
		{
			for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
			{
				for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
				{
					const char *pPartName = (Part == protocol7::SKINPART_MARKING || Part == protocol7::SKINPART_DECORATION) ? "" : "standard";
					str_copy(Out.m_aSixup[Dummy].m_aaSkinPartNames[Part], pPartName);
				}
				Out.m_aSixup[Dummy].m_BotDecoration = false;
				Out.m_aSixup[Dummy].m_XmasHat = false;
			}
		}
	}

	// 兜底皮肤：优先 "default"，其次沿用上游的占位皮肤（其贴图为空，会由渲染层的
	// IsDrawableTexture 守卫跳过绘制），绝不留下一份「已 Reset 但被当作有效」的渲染信息。
	bool ApplyDefaultSkin(CGameClient *pGameClient, CTeeRenderInfo &Info, unsigned SkinDescriptorFlags)
	{
		if(!pGameClient)
			return false;

		Info.Reset();
		bool Ready = false;
		if(SkinDescriptorFlags & CSkinDescriptor::FLAG_SIX)
		{
			// 用 Find 而非 FindOrNullptr：Find 在 "default" 不可用时还有占位皮肤这一级兜底。
			const CSkin *pSkin = pGameClient->m_Skins.Find("default");
			if(pSkin != nullptr)
			{
				Info.Apply(pSkin);
				Ready = Info.SixDescriptorReady();
			}
		}

		if(SkinDescriptorFlags & CSkinDescriptor::FLAG_SEVEN)
		{
			for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
			{
				for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
				{
					const CSkins7::CSkinPart *pPart = pGameClient->m_Skins7.FindDefaultSkinPart(Part);
					if(pPart)
						pPart->ApplyTo(Info.m_aSixup[Dummy]);
					pGameClient->m_Skins7.ApplyColorTo(Info.m_aSixup[Dummy], false, 0, Part);
				}
				Info.m_aSixup[Dummy].m_HatTexture.Invalidate();
				Info.m_aSixup[Dummy].m_BotTexture.Invalidate();
			}
			Ready = Info.SevenDescriptorReady();
		}
		return Ready;
	}

	void CopySkinColorsOnly(CTeeRenderInfo &Target, const CTeeRenderInfo &Source)
	{
		Target.m_CustomColoredSkin = Source.m_CustomColoredSkin;
		Target.m_ColorBody = Source.m_ColorBody;
		Target.m_ColorFeet = Source.m_ColorFeet;
		for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
		{
			for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
			{
				Target.m_aSixup[Dummy].m_aUseCustomColors[Part] = Source.m_aSixup[Dummy].m_aUseCustomColors[Part];
				Target.m_aSixup[Dummy].m_aColors[Part] = Source.m_aSixup[Dummy].m_aColors[Part];
			}
		}
	}

	bool HasDrawableSevenSkin(const CTeeRenderInfo &Info)
	{
		return std::any_of(std::begin(Info.m_aSixup), std::end(Info.m_aSixup), [](const CTeeRenderInfo::CSixup &Sixup) {
			return CTeeRenderInfo::IsDrawableTexture(Sixup.PartTexture(protocol7::SKINPART_BODY));
		});
	}
}

void CGameClient::CClientData::UpdateRenderInfo()
{
	const CSkinDescriptor SkinDescriptor = ToSkinDescriptor();
	CSkinDescriptor RenderSkinDescriptor = SkinDescriptor;
	CTeeRenderInfo NewRenderInfo = m_pSkinInfo->TeeRenderInfo();
	const bool DescriptorRenderInfoReady = m_pSkinInfo->DescriptorRenderInfoReady();
	if(m_RenderInfoSkinDescriptor != SkinDescriptor && m_RenderInfoFallbackResidencyDescriptor != SkinDescriptor)
		m_RenderInfoFallbackResidencyRequested = false;
	const bool TargetUsesSevenSkin = (SkinDescriptor.m_Flags & CSkinDescriptor::FLAG_SEVEN) != 0;
	const bool PreviousRenderInfoUsesSevenSkin = HasDrawableSevenSkin(m_RenderInfo);
	const bool MayReusePreviousRenderInfo = TargetUsesSevenSkin || !PreviousRenderInfoUsesSevenSkin;
	// 句柄「看起来有效」不等于纹理还在：设备重建、槽位释放、皮肤贴图被卸载之后，
	// 继续复用旧渲染信息就会把 Tee 画成没有贴图的实心白块。失效时改走下面的 default 皮肤回退。
	const bool PreviousRenderInfoAlive = !m_RenderInfo.HasStaleTexture(m_pGameClient != nullptr ? m_pGameClient->Graphics() : nullptr);
	if(!DescriptorRenderInfoReady && MayReusePreviousRenderInfo && PreviousRenderInfoAlive && m_RenderInfo.Valid())
	{
		if(!m_RenderInfoFallbackResidencyRequested && m_RenderInfoSkinDescriptor.m_aSkinName[0] != '\0')
		{
			m_pGameClient->m_Skins.FindContainerOrNullptr(m_RenderInfoSkinDescriptor.m_aSkinName);
			m_RenderInfoFallbackResidencyRequested = true;
			m_RenderInfoFallbackResidencyDescriptor = SkinDescriptor;
		}
		const CTeeRenderInfo SkinProperties = NewRenderInfo;
		NewRenderInfo = m_RenderInfo;
		CopySkinColorsOnly(NewRenderInfo, SkinProperties);
	}
	else if(!DescriptorRenderInfoReady)
	{
		const float OriginalSize = NewRenderInfo.m_Size;
		const CTeeRenderInfo PreviousRenderInfo = m_RenderInfo;
		BuildDefaultSkinDescriptor(RenderSkinDescriptor, SkinDescriptor.m_Flags);
		if(!ApplyDefaultSkin(m_pGameClient, NewRenderInfo, SkinDescriptor.m_Flags))
		{
			// 默认皮肤也不可绘制（贴图被卸载或异步任务尚未提交）。此时不能保留一份
			// 无有效贴图的渲染信息，否则渲染层会把无效句柄当作纹理绘制成白色方块。
			// 优先沿用上一帧可绘制且句柄仍存活的渲染信息；否则彻底清空，让渲染层跳过绘制。
			if(PreviousRenderInfo.Valid() && PreviousRenderInfoAlive)
			{
				const CTeeRenderInfo SkinProperties = NewRenderInfo;
				NewRenderInfo = PreviousRenderInfo;
				CopySkinColorsOnly(NewRenderInfo, SkinProperties);
			}
			else
			{
				NewRenderInfo.Reset();
			}
		}
		NewRenderInfo.m_Size = OriginalSize;
	}

	// force team colors
	if(m_pGameClient->IsTeamPlay())
	{
		NewRenderInfo.m_CustomColoredSkin = true;
		for(auto &Sixup : NewRenderInfo.m_aSixup)
		{
			std::fill(std::begin(Sixup.m_aUseCustomColors), std::end(Sixup.m_aUseCustomColors), true);
		}

		if(m_Team >= TEAM_RED && m_Team <= TEAM_BLUE)
		{
			const int aTeamColors[2] = {65461, 10223541};
			NewRenderInfo.m_ColorBody = color_cast<ColorRGBA>(ColorHSLA(aTeamColors[m_Team]));
			NewRenderInfo.m_ColorFeet = color_cast<ColorRGBA>(ColorHSLA(aTeamColors[m_Team]));

			// 0.7
			for(auto &Sixup : NewRenderInfo.m_aSixup)
			{
				const ColorRGBA aTeamColorsSixup[2] = {
					ColorRGBA(0.753f, 0.318f, 0.318f, 1.0f),
					ColorRGBA(0.318f, 0.471f, 0.753f, 1.0f)};
				const ColorRGBA aMarkingColorsSixup[2] = {
					ColorRGBA(0.824f, 0.345f, 0.345f, 1.0f),
					ColorRGBA(0.345f, 0.514f, 0.824f, 1.0f)};
				float MarkingAlpha = Sixup.m_aColors[protocol7::SKINPART_MARKING].a;
				for(auto &Color : Sixup.m_aColors)
				{
					Color = aTeamColorsSixup[m_Team];
				}
				if(MarkingAlpha > 0.1f)
				{
					Sixup.m_aColors[protocol7::SKINPART_MARKING] = aMarkingColorsSixup[m_Team];
				}
			}
		}
		else
		{
			NewRenderInfo.m_ColorBody = color_cast<ColorRGBA>(ColorHSLA(12829350));
			NewRenderInfo.m_ColorFeet = color_cast<ColorRGBA>(ColorHSLA(12829350));
			for(auto &Sixup : NewRenderInfo.m_aSixup)
			{
				for(auto &Color : Sixup.m_aColors)
				{
					Color = color_cast<ColorRGBA>(ColorHSLA(12829350));
				}
			}
		}
	}

	if(m_pGameClient != nullptr && m_pGameClient->ShouldHideStreamerSkin(m_ClientId))
	{
		CTeeRenderInfo OriginalInfo = NewRenderInfo;
		const float OriginalSize = NewRenderInfo.m_Size;
		const bool KeepTeamColors = m_pGameClient->IsTeamPlay();

		if(!ApplyDefaultSkin(m_pGameClient, NewRenderInfo, SkinDescriptor.m_Flags))
		{
			// 完全屏蔽时不能回退原皮肤；其他情况沿用已有的资源缺失回退。
			if(OriginalInfo.Valid() && !m_pGameClient->ShouldBlockWarListPlayer(m_ClientId))
			{
				const CTeeRenderInfo SkinProperties = NewRenderInfo;
				NewRenderInfo = OriginalInfo;
				CopySkinColorsOnly(NewRenderInfo, SkinProperties);
			}
			else
			{
				NewRenderInfo.Reset();
			}
		}
		NewRenderInfo.m_Size = OriginalSize;

		if(KeepTeamColors)
		{
			NewRenderInfo.m_CustomColoredSkin = true;
			NewRenderInfo.m_ColorBody = OriginalInfo.m_ColorBody;
			NewRenderInfo.m_ColorFeet = OriginalInfo.m_ColorFeet;
			for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
			{
				for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
				{
					NewRenderInfo.m_aSixup[Dummy].m_aUseCustomColors[Part] = OriginalInfo.m_aSixup[Dummy].m_aUseCustomColors[Part];
					NewRenderInfo.m_aSixup[Dummy].m_aColors[Part] = OriginalInfo.m_aSixup[Dummy].m_aColors[Part];
				}
			}
		}
	}

	// 异步资源尚未提交时，继续使用上一份资源身份；否则会在空白窗口期间提前播放切换动画。
	if(!DescriptorRenderInfoReady && !TargetUsesSevenSkin && PreviousRenderInfoUsesSevenSkin)
	{
		m_SkinTransitionPreviousRenderInfo.Reset();
		m_SkinTransitionStart.reset();
	}
	if(!DescriptorRenderInfoReady)
		RenderSkinDescriptor = m_RenderInfoSkinDescriptor;
	const auto SameTexture = [](const IGraphics::CTextureHandle &Left, const IGraphics::CTextureHandle &Right) {
		return Left.Id() == Right.Id() && Left.Generation() == Right.Generation();
	};
	const auto SameSkinTextures = [&SameTexture](const CSkin::CSkinTextures &Left, const CSkin::CSkinTextures &Right) {
		return SameTexture(Left.m_Body, Right.m_Body) && SameTexture(Left.m_BodyOutline, Right.m_BodyOutline) &&
		       SameTexture(Left.m_Feet, Right.m_Feet) && SameTexture(Left.m_FeetOutline, Right.m_FeetOutline) &&
		       SameTexture(Left.m_Hands, Right.m_Hands) && SameTexture(Left.m_HandsOutline, Right.m_HandsOutline) &&
		       std::equal(std::begin(Left.m_aEyes), std::end(Left.m_aEyes), std::begin(Right.m_aEyes), [&SameTexture](const auto &A, const auto &B) { return SameTexture(A, B); });
	};
	bool ResourceChanged = !SameSkinTextures(m_RenderInfo.m_OriginalRenderSkin, NewRenderInfo.m_OriginalRenderSkin) ||
			       !SameSkinTextures(m_RenderInfo.m_ColorableRenderSkin, NewRenderInfo.m_ColorableRenderSkin);
	for(int Dummy = 0; Dummy < NUM_DUMMIES && !ResourceChanged; ++Dummy)
	{
		for(int Part = 0; Part < protocol7::NUM_SKINPARTS && !ResourceChanged; ++Part)
		{
			ResourceChanged = !SameTexture(m_RenderInfo.m_aSixup[Dummy].m_aOriginalTextures[Part], NewRenderInfo.m_aSixup[Dummy].m_aOriginalTextures[Part]) ||
					  !SameTexture(m_RenderInfo.m_aSixup[Dummy].m_aColorableTextures[Part], NewRenderInfo.m_aSixup[Dummy].m_aColorableTextures[Part]);
		}
	}
	if(DescriptorRenderInfoReady && (m_RenderInfoSkinDescriptor != SkinDescriptor || ResourceChanged))
		++m_RenderInfoSkinGeneration;
	UpdateSkinChangeTransition(NewRenderInfo, RenderSkinDescriptor);
	m_RenderInfo = NewRenderInfo;
	m_RenderInfoSkinDescriptor = DescriptorRenderInfoReady ? SkinDescriptor : m_RenderInfoSkinDescriptor;
	if(DescriptorRenderInfoReady)
	{
		m_RenderInfoFallbackResidencyRequested = false;
		m_RenderInfoFallbackResidencyDescriptor = {};
	}
}

void CGameClient::CClientData::UpdateSkinChangeTransition(const CTeeRenderInfo &NewRenderInfo, const CSkinDescriptor &SkinDescriptor)
{
	CSkinTransitionKey Key;
	Key.m_SkinDescriptor = SkinDescriptor;
	Key.m_SkinGeneration = m_RenderInfoSkinGeneration;
	const int LocalDummy = LocalSkinConfigIndex();
	const bool UseServerControlledSkin = LocalDummy >= 0 && m_pGameClient->ShouldUseServerControlledLocalSkin();
	Key.m_UseCustomColor = UseServerControlledSkin ? m_UseCustomColor : (LocalDummy >= 0 ? (LocalDummy ? g_Config.m_ClDummyUseCustomColor : g_Config.m_ClPlayerUseCustomColor) : m_UseCustomColor);
	Key.m_ColorBody = UseServerControlledSkin ? m_ColorBody : (LocalDummy >= 0 ? (LocalDummy ? g_Config.m_ClDummyColorBody : g_Config.m_ClPlayerColorBody) : m_ColorBody);
	Key.m_ColorFeet = UseServerControlledSkin ? m_ColorFeet : (LocalDummy >= 0 ? (LocalDummy ? g_Config.m_ClDummyColorFeet : g_Config.m_ClPlayerColorFeet) : m_ColorFeet);
	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
		{
			if(UseServerControlledSkin)
			{
				Key.m_aaSixupUseCustomColors[Dummy][Part] = m_aSixup[LocalDummy].m_aUseCustomColors[Part];
				Key.m_aaSixupSkinPartColors[Dummy][Part] = m_aSixup[LocalDummy].m_aSkinPartColors[Part];
			}
			else if(LocalDummy >= 0)
			{
				Key.m_aaSixupUseCustomColors[Dummy][Part] = *CSkins7::ms_apUCCVariables[LocalDummy][Part];
				Key.m_aaSixupSkinPartColors[Dummy][Part] = *CSkins7::ms_apColorVariables[LocalDummy][Part];
			}
			else
			{
				Key.m_aaSixupUseCustomColors[Dummy][Part] = m_aSixup[Dummy].m_aUseCustomColors[Part];
				Key.m_aaSixupSkinPartColors[Dummy][Part] = m_aSixup[Dummy].m_aSkinPartColors[Part];
			}
		}
	}
	if(m_pGameClient != nullptr && m_pGameClient->ShouldHideStreamerSkin(m_ClientId))
	{
		m_LastSkinTransitionKey = Key;
		m_HasSkinTransitionKey = true;
		m_SkinTransitionPreviousRenderInfo.Reset();
		m_SkinTransitionStart.reset();
		return;
	}

	const bool HidesPreviousSevenSkin =
		(SkinDescriptor.m_Flags & CSkinDescriptor::FLAG_SEVEN) == 0 && HasDrawableSevenSkin(m_RenderInfo);
	if(HidesPreviousSevenSkin)
	{
		m_LastSkinTransitionKey = Key;
		m_HasSkinTransitionKey = true;
		m_SkinTransitionPreviousRenderInfo.Reset();
		m_SkinTransitionStart.reset();
		return;
	}

	const bool IsTransitionClient = m_pGameClient != nullptr && m_pGameClient->ShouldRunSkinChangeTransition(m_ClientId);
	if(!IsTransitionClient)
	{
		m_LastSkinTransitionKey = Key;
		m_HasSkinTransitionKey = true;
		m_SkinTransitionPreviousRenderInfo.Reset();
		m_SkinTransitionStart.reset();
		return;
	}

	if(!g_Config.m_QmSkinChangeTransition || g_Config.m_QmSkinChangeTransitionMs <= 0)
	{
		m_LastSkinTransitionKey = Key;
		m_HasSkinTransitionKey = true;
		m_SkinTransitionPreviousRenderInfo.Reset();
		m_SkinTransitionStart.reset();
		return;
	}

	const ESkinChangeTransitionAction Action = ResolveSkinChangeTransitionAction(
		m_HasSkinTransitionKey,
		!(m_LastSkinTransitionKey.m_SkinDescriptor == Key.m_SkinDescriptor),
		!(m_LastSkinTransitionKey == Key));
	if(Action == ESkinChangeTransitionAction::START && m_RenderInfo.Valid() && NewRenderInfo.Valid())
	{
		const std::chrono::nanoseconds Now = time_get_nanoseconds();
		const bool TransitionActive = m_SkinTransitionStart.has_value() &&
					      m_SkinTransitionPreviousRenderInfo.Valid() &&
					      SkinChangeTransitionProgress(Now) < 1.0f;
		m_SkinTransitionPreviousRenderInfo = TransitionActive ? m_SkinTransitionPreviousRenderInfo : m_RenderInfo;
		m_SkinTransitionStart = Now;
	}
	else if(Action != ESkinChangeTransitionAction::KEEP)
	{
		m_SkinTransitionPreviousRenderInfo.Reset();
		m_SkinTransitionStart.reset();
	}

	m_LastSkinTransitionKey = Key;
	m_HasSkinTransitionKey = true;
}

float CGameClient::CClientData::SkinChangeTransitionProgress(std::chrono::nanoseconds Now) const
{
	if(!m_SkinTransitionStart.has_value())
	{
		return 1.0f;
	}

	const float ElapsedSeconds = std::chrono::duration<float>(Now - m_SkinTransitionStart.value()).count();
	if(!g_Config.m_QmSkinChangeTransition)
	{
		return 1.0f;
	}
	return ResolveSkinChangeTransitionProgress(ElapsedSeconds, g_Config.m_QmSkinChangeTransitionMs);
}

const CTeeRenderInfo *CGameClient::CClientData::SkinChangePreviousRenderInfo(std::chrono::nanoseconds Now) const
{
	if(!g_Config.m_QmSkinChangeTransition || g_Config.m_QmSkinChangeTransitionMs <= 0 || !m_SkinTransitionStart.has_value() || SkinChangeTransitionProgress(Now) >= 1.0f || !m_SkinTransitionPreviousRenderInfo.Valid())
	{
		return nullptr;
	}

	return &m_SkinTransitionPreviousRenderInfo;
}

void CGameClient::CClientData::Reset()
{
	m_RenderInfoSkinDescriptor = {};
	m_RenderInfoFallbackResidencyDescriptor = {};
	m_RenderInfoSkinGeneration = 0;
	m_RenderInfoFallbackResidencyRequested = false;
	m_UseCustomColor = 0;
	m_ColorBody = 0;
	m_ColorFeet = 0;

	m_aName[0] = '\0';
	m_aClan[0] = '\0';
	m_Country = -1;
	str_copy(m_aSkinName, "default");

	m_Team = 0;
	m_Emoticon = 0;
	m_EmoticonStartFraction = 0;
	m_EmoticonStartTick = -1;

	m_Solo = false;
	m_Jetpack = false;
	m_CollisionDisabled = false;
	m_EndlessHook = false;
	m_EndlessJump = false;
	m_HammerHitDisabled = false;
	m_GrenadeHitDisabled = false;
	m_LaserHitDisabled = false;
	m_ShotgunHitDisabled = false;
	m_HookHitDisabled = false;
	m_Super = false;
	m_Invincible = false;
	m_HasTelegunGun = false;
	m_HasTelegunGrenade = false;
	m_HasTelegunLaser = false;
	m_FreezeEnd = 0;
	m_DeepFrozen = false;
	m_LiveFrozen = false;
	m_IsInFreeze = false;
	m_HudFrozenTeeState = {};

	m_Predicted.Reset();
	m_PrevPredicted.Reset();

	// TClient
	m_RegularPredicted.Reset();
	m_ValidAntipingSmooth = false;

	if(m_pSkinInfo != nullptr)
	{
		// Make sure other `shared_ptr`s to this skin info will not use the refresh callback that refers to this reset client data
		m_pSkinInfo->SetRefreshCallback(nullptr);
		m_pSkinInfo = nullptr;
	}
	m_RenderInfo.Reset();
	m_SkinTransitionPreviousRenderInfo.Reset();
	m_SkinTransitionStart.reset();
	m_HasSkinTransitionKey = false;

	m_Angle = 0.0f;
	m_Active = false;
	m_ChatIgnore = false;
	m_EmoticonIgnore = false;
	m_Friend = false;
	m_Foe = false;

	m_AuthLevel = AUTHED_NO;
	m_Afk = false;
	m_Paused = false;
	m_Spec = false;

	std::fill(std::begin(m_aSwitchStates), std::end(m_aSwitchStates), 0);

	m_Snapped.m_Tick = -1;
	m_Evolved.m_Tick = -1;

	for(auto &PreInput : m_aPreInputs)
	{
		PreInput.m_IntendedTick = -1;
	}

	m_RenderCur.m_Tick = -1;
	m_RenderPrev.m_Tick = -1;
	m_RenderPos = vec2(0.0f, 0.0f);
	ResetPredictionSamples(*this, m_RenderPos);
	m_SpecCharPresent = false;
	m_SpecChar = vec2(0.0f, 0.0f);

	// Chat bubble
	m_aChatBubbleText[0] = '\0';
	m_ChatBubbleStartTick = 0;
	m_ChatBubbleExpireTick = 0;

	for(auto &Info : m_aSixup)
		Info.Reset();
}

CSkinDescriptor CGameClient::CClientData::ToSkinDescriptor() const
{
	CSkinDescriptor SkinDescriptor;

	const int ClientId = this->ClientId();
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return SkinDescriptor;

	CTranslationContext::CClientData &TranslatedClient = m_pGameClient->m_pClient->m_TranslationContext.m_aClients[ClientId];
	const int LocalDummy = LocalSkinConfigIndex();
	if(LocalDummy >= 0)
	{
		BuildLocalSkinDescriptor(SkinDescriptor, LocalDummy);
		return SkinDescriptor;
	}

	const bool Sixup = m_pGameClient->m_pClient->IsSixup();
	// 0.6 远端玩家始终使用快照皮肤，无需查询本地皮肤的服务器策略。
	const bool UseServerControlledSkin =
		Sixup && m_pGameClient->m_pClient->State() == IClient::STATE_ONLINE && m_pGameClient->ShouldUseServerControlledLocalSkin();
	// 与 BuildLocalSkinDescriptor 同源：协议版本决定可用皮肤部件族，白名单只决定是否采用服务器皮肤。
	const EServerSkinProtocol Protocol = ResolveServerSkinProtocol(
		Sixup, UseServerControlledSkin, TranslatedClient.m_Active);
	if(Protocol == EServerSkinProtocol::SEVEN)
	{
		SkinDescriptor.m_Flags |= CSkinDescriptor::FLAG_SEVEN;
		for(int Dummy = 0; Dummy < NUM_DUMMIES; Dummy++)
		{
			for(int Part = 0; Part < protocol7::NUM_SKINPARTS; Part++)
			{
				str_copy(SkinDescriptor.m_aSixup[Dummy].m_aaSkinPartNames[Part], m_aSixup[Dummy].m_aaSkinPartNames[Part]);
			}
			SkinDescriptor.m_aSixup[Dummy].m_XmasHat = time_season() == ETimeSeason::XMAS;
			SkinDescriptor.m_aSixup[Dummy].m_BotDecoration = (TranslatedClient.m_PlayerFlags7 & protocol7::PLAYERFLAG_BOT) != 0;
		}
	}
	else if(Protocol == EServerSkinProtocol::SIX && m_Active)
	{
		SkinDescriptor.m_Flags |= CSkinDescriptor::FLAG_SIX;
		str_copy(SkinDescriptor.m_aSkinName, m_aSkinName);
		NormalizeSixupSkinName(SkinDescriptor.m_aSkinName, sizeof(SkinDescriptor.m_aSkinName));
	}

	return SkinDescriptor;
}

void CGameClient::UpdateLocalSkinInfo(int Dummy)
{
	if(Dummy < 0 || Dummy >= NUM_DUMMIES)
	{
		return;
	}

	const int ClientId = m_aLocalIds[Dummy];
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
	{
		return;
	}

	m_aClients[ClientId].UpdateSkinInfo();
}

void CGameClient::CClientData::CSixup::Reset()
{
	for(int i = 0; i < protocol7::NUM_SKINPARTS; ++i)
	{
		m_aaSkinPartNames[i][0] = '\0';
		m_aUseCustomColors[i] = 0;
		m_aSkinPartColors[i] = 0;
	}
}

void CGameClient::SendSwitchTeam(int Team)
{
	if(qm_mobile_spectator::Enabled() && Team != TEAM_SPECTATORS)
		return;
	if(Team == TEAM_SPECTATORS)
		m_FastPractice.PrepareForSpectating();

	CNetMsg_Cl_SetTeam Msg;
	Msg.m_Team = Team;
	Client()->SendPackMsgActive(&Msg, MSGFLAG_VITAL);
}

void CGameClient::SendStartInfo7(bool Dummy)
{
	const char *pClanToSend = Dummy ? Config()->m_ClDummyClan : Config()->m_PlayerClan;

	protocol7::CNetMsg_Cl_StartInfo Msg;
	Msg.m_pName = Dummy ? Client()->DummyName() : Client()->PlayerName();
	Msg.m_pClan = pClanToSend;
	Msg.m_Country = Dummy ? Config()->m_ClDummyCountry : Config()->m_PlayerCountry;
	for(int p = 0; p < protocol7::NUM_SKINPARTS; p++)
	{
		Msg.m_apSkinPartNames[p] = CSkins7::ms_apSkinVariables[(int)Dummy][p];
		Msg.m_aUseCustomColors[p] = *CSkins7::ms_apUCCVariables[(int)Dummy][p];
		Msg.m_aSkinPartColors[p] = *CSkins7::ms_apColorVariables[(int)Dummy][p];
	}
	CMsgPacker Packer(&Msg, false, true);
	if(Msg.Pack(&Packer))
		return;
	Client()->SendMsg((int)Dummy, &Packer, MSGFLAG_VITAL | MSGFLAG_FLUSH);
	m_aCheckInfo[(int)Dummy] = -1;
}

void CGameClient::SendSkinChange7(bool Dummy)
{
	protocol7::CNetMsg_Cl_SkinChange Msg;
	for(int p = 0; p < protocol7::NUM_SKINPARTS; p++)
	{
		Msg.m_apSkinPartNames[p] = CSkins7::ms_apSkinVariables[(int)Dummy][p];
		Msg.m_aUseCustomColors[p] = *CSkins7::ms_apUCCVariables[(int)Dummy][p];
		Msg.m_aSkinPartColors[p] = *CSkins7::ms_apColorVariables[(int)Dummy][p];
	}
	CMsgPacker Packer(&Msg, false, true);
	if(Msg.Pack(&Packer))
		return;
	Client()->SendMsg((int)Dummy, &Packer, MSGFLAG_VITAL | MSGFLAG_FLUSH);
	m_aCheckInfo[(int)Dummy] = Client()->GameTickSpeed();
}

bool CGameClient::GotWantedSkin7(bool Dummy)
{
	// validate the wanted skinparts before comparison
	// because the skin parts we compare against are also validated
	// otherwise it tries to resend the skin info when the eyes are set to "negative"
	// in team based modes
	char aSkinParts[protocol7::NUM_SKINPARTS][protocol7::MAX_SKIN_ARRAY_SIZE];
	char *apSkinPartsPtr[protocol7::NUM_SKINPARTS];
	int aUCCVars[protocol7::NUM_SKINPARTS];
	int aColorVars[protocol7::NUM_SKINPARTS];
	for(int SkinPart = 0; SkinPart < protocol7::NUM_SKINPARTS; SkinPart++)
	{
		str_copy(aSkinParts[SkinPart], CSkins7::ms_apSkinVariables[(int)Dummy][SkinPart], protocol7::MAX_SKIN_ARRAY_SIZE);
		apSkinPartsPtr[SkinPart] = aSkinParts[SkinPart];
		aUCCVars[SkinPart] = *CSkins7::ms_apUCCVariables[(int)Dummy][SkinPart];
		aColorVars[SkinPart] = *CSkins7::ms_apColorVariables[(int)Dummy][SkinPart];
	}
	m_Skins7.ValidateSkinParts(apSkinPartsPtr, aUCCVars, aColorVars, m_pClient->m_TranslationContext.m_GameFlags);

	for(int SkinPart = 0; SkinPart < protocol7::NUM_SKINPARTS; SkinPart++)
	{
		if(str_comp(m_aClients[m_aLocalIds[(int)Dummy]].m_aSixup[(int)Dummy].m_aaSkinPartNames[SkinPart], apSkinPartsPtr[SkinPart]))
			return false;
		if(m_aClients[m_aLocalIds[(int)Dummy]].m_aSixup[(int)Dummy].m_aUseCustomColors[SkinPart] != aUCCVars[SkinPart])
			return false;
		if(m_aClients[m_aLocalIds[(int)Dummy]].m_aSixup[(int)Dummy].m_aSkinPartColors[SkinPart] != aColorVars[SkinPart])
			return false;
	}

	// TODO: add name change ddnet extension to 0.7 protocol
	// if(str_comp(m_aClients[m_aLocalIds[(int)Dummy]].m_aName, Dummy ? Client()->DummyName() : Client()->PlayerName()))
	// 	return false;
	// if(str_comp(m_aClients[m_aLocalIds[(int)Dummy]].m_aClan, Dummy ? g_Config.m_ClDummyClan : g_Config.m_PlayerClan))
	// 	return false;
	// if(m_aClients[m_aLocalIds[(int)Dummy]].m_Country != (Dummy ? g_Config.m_ClDummyCountry : g_Config.m_PlayerCountry))
	// 	return false;

	return true;
}

void CGameClient::SendInfo(bool Start)
{
	if(!Start && m_TClient.IsFinishRenamePending(0))
		return;

	UpdateLocalSkinInfo(0);

	if(m_pClient->IsSixup())
	{
		if(Start)
			SendStartInfo7(false);
		else
			SendSkinChange7(false);
		return;
	}
	if(Start)
	{
		CNetMsg_Cl_StartInfo Msg;
		Msg.m_pName = Client()->PlayerName();
		Msg.m_pClan = g_Config.m_PlayerClan;
		Msg.m_Country = g_Config.m_PlayerCountry;
		Msg.m_pSkin = g_Config.m_ClPlayerSkin;
		Msg.m_UseCustomColor = g_Config.m_ClPlayerUseCustomColor;
		Msg.m_ColorBody = g_Config.m_ClPlayerColorBody;
		Msg.m_ColorFeet = g_Config.m_ClPlayerColorFeet;
		CMsgPacker Packer(&Msg);
		Msg.Pack(&Packer);
		Client()->SendMsg(IClient::CONN_MAIN, &Packer, MSGFLAG_VITAL | MSGFLAG_FLUSH);
		m_aCheckInfo[0] = -1;
	}
	else
	{
		CNetMsg_Cl_ChangeInfo Msg;
		Msg.m_pName = Client()->PlayerName();
		Msg.m_pClan = g_Config.m_PlayerClan;
		Msg.m_Country = g_Config.m_PlayerCountry;
		Msg.m_pSkin = g_Config.m_ClPlayerSkin;
		Msg.m_UseCustomColor = g_Config.m_ClPlayerUseCustomColor;
		Msg.m_ColorBody = g_Config.m_ClPlayerColorBody;
		Msg.m_ColorFeet = g_Config.m_ClPlayerColorFeet;
		CMsgPacker Packer(&Msg);
		Msg.Pack(&Packer);
		Client()->SendMsg(IClient::CONN_MAIN, &Packer, MSGFLAG_VITAL);
		m_aCheckInfo[0] = Client()->GameTickSpeed();
	}
}

void CGameClient::SendDummyInfo(bool Start)
{
	if(!Start && m_TClient.IsFinishRenamePending(1))
		return;
	UpdateLocalSkinInfo(1);

	if(m_pClient->IsSixup())
	{
		if(Start)
			SendStartInfo7(true);
		else
			SendSkinChange7(true);
		return;
	}
	if(Start)
	{
		CNetMsg_Cl_StartInfo Msg;
		Msg.m_pName = Client()->DummyName();
		Msg.m_pClan = g_Config.m_ClDummyClan;
		Msg.m_Country = g_Config.m_ClDummyCountry;
		Msg.m_pSkin = g_Config.m_ClDummySkin;
		Msg.m_UseCustomColor = g_Config.m_ClDummyUseCustomColor;
		Msg.m_ColorBody = g_Config.m_ClDummyColorBody;
		Msg.m_ColorFeet = g_Config.m_ClDummyColorFeet;
		CMsgPacker Packer(&Msg);
		Msg.Pack(&Packer);
		Client()->SendMsg(IClient::CONN_DUMMY, &Packer, MSGFLAG_VITAL);
		m_aCheckInfo[1] = -1;
	}
	else
	{
		CNetMsg_Cl_ChangeInfo Msg;
		Msg.m_pName = Client()->DummyName();
		Msg.m_pClan = g_Config.m_ClDummyClan;
		Msg.m_Country = g_Config.m_ClDummyCountry;
		Msg.m_pSkin = g_Config.m_ClDummySkin;
		Msg.m_UseCustomColor = g_Config.m_ClDummyUseCustomColor;
		Msg.m_ColorBody = g_Config.m_ClDummyColorBody;
		Msg.m_ColorFeet = g_Config.m_ClDummyColorFeet;
		CMsgPacker Packer(&Msg);
		Msg.Pack(&Packer);
		Client()->SendMsg(IClient::CONN_DUMMY, &Packer, MSGFLAG_VITAL);
		m_aCheckInfo[1] = Client()->GameTickSpeed();
	}
}

void CGameClient::SendKill()
{
	if(m_FastPractice.ConsumeKillCommand())
		return;

	// 自杀保护：只拦截客户端主动发起的自杀（K 键 / kill 命令）。
	// fast practice 直杀与服务端发起的击杀不受影响；demo 回放路径不拦截。
	// 拦截状态由 m_QmSelfKillProtection 决定：开局取配置默认值（默认关闭），
	// 之后只由玩家按键/勾选或显式配置的自动开启延迟改变。
	if(m_QmSelfKillProtection.BlocksKill() && Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		// 提示每秒最多刷一次，避免按住 K 键刷屏。
		const int64_t Now = time_get();
		if(m_QmSelfKillHintLastTime == 0 || Now - m_QmSelfKillHintLastTime >= time_freq())
		{
			m_QmSelfKillHintLastTime = Now;
			char aBuf[256];
			str_copy(aBuf, Localize("Client self-kill is disabled (server commands are not affected)"), sizeof(aBuf));
			// 优先走通知栏本地回显；回显开关关闭时退回控制台输出，保证提示不丢。
			// 颜色与聊天客户端消息一致（cl_message_client_color），入队固化避免后续配置变化改写旧通知。
			if(!m_QmHudNotifications.QueueEcho(aBuf, g_Config.m_ClMessageClientColor))
				dbg_msg("client", "%s", aBuf);
		}
		return;
	}

	CNetMsg_Cl_Kill Msg;
	Client()->SendPackMsgActive(&Msg, MSGFLAG_VITAL);

	if(g_Config.m_ClDummyCopyMoves)
	{
		CMsgPacker MsgP(NETMSGTYPE_CL_KILL, false);
		Client()->SendMsg(!g_Config.m_ClDummy, &MsgP, MSGFLAG_VITAL);
	}
}

void CGameClient::SendKill() const
{
	const_cast<CGameClient *>(this)->SendKill();
}

void CGameClient::SendReadyChange7()
{
	if(!Client()->IsSixup())
	{
		log_error("client", "You have to be connected to a 0.7 server to use 'ready_change'");
		return;
	}
	protocol7::CNetMsg_Cl_ReadyChange Msg;
	Client()->SendPackMsgActive(&Msg, MSGFLAG_VITAL, true);
}

void CGameClient::ConTeam(IConsole::IResult *pResult, void *pUserData)
{
	((CGameClient *)pUserData)->SendSwitchTeam(pResult->GetInteger(0));
}

void CGameClient::ConKill(IConsole::IResult *pResult, void *pUserData)
{
	((CGameClient *)pUserData)->SendKill();
}

void CGameClient::ConQmSelfKillOff(IConsole::IResult *pResult, void *pUserData)
{
	CGameClient *pSelf = static_cast<CGameClient *>(pUserData);
	pSelf->SetQmSelfKillProtection(false, true);
}

void CGameClient::ConQmSelfKillOn(IConsole::IResult *pResult, void *pUserData)
{
	CGameClient *pSelf = static_cast<CGameClient *>(pUserData);
	pSelf->SetQmSelfKillProtection(true, true);
}

// 手动开关：同时写运行时状态与配置。配置是玩家的默认状态，
// 让"这次关掉"在换图、重连后仍然有效；自动开启只会读配置里的延迟，
// 不会把自动触发的结果写回配置（否则下次启动会自己开着）。
void CGameClient::SetQmSelfKillProtection(bool Enabled, bool Announce)
{
	m_QmSelfKillProtection.SetEnabled(Enabled);
	g_Config.m_QmSelfKillEnabled = Enabled ? 1 : 0;
	if(!Announce)
		return;
	// 幂等回显：重复设置同值也提示，保证按键操作有确认反馈。
	char aBuf[256];
	str_copy(aBuf, Localize(Enabled ? "Client self-kill is enabled" : "Client self-kill is disabled (K key / kill command will be ignored)"), sizeof(aBuf));
	if(!m_QmHudNotifications.QueueEcho(aBuf, g_Config.m_ClMessageClientColor))
		dbg_msg("client", "%s", aBuf);
}

// 每帧推进自动开启计时：只有玩家显式设置了延迟才会到点开启，默认永不触发。
// 用墙钟时间推进而不是渲染帧时间：帧时间被夹在 0.1s，掉帧时"进图 N 分钟"会被拉长。
void CGameClient::UpdateQmSelfKillProtection()
{
	m_QmSelfKillProtection.Configure(g_Config.m_QmSelfKillEnabled != 0, g_Config.m_QmSelfKillAutoDelay * 60);
	// 只在真正进入对局（在线）时计时：菜单、连接中、demo 回放都不推进，
	// 玩家看到的"开始游戏后 N 分钟"才是他实际在玩的时间。
	const bool InGame = Client()->State() == IClient::STATE_ONLINE;
	if(!InGame)
	{
		m_QmSelfKillWallClockLastTime = 0;
		return;
	}
	const int64_t Now = time_get();
	float DeltaSeconds = 0.0f;
	if(m_QmSelfKillWallClockLastTime != 0 && Now > m_QmSelfKillWallClockLastTime)
		DeltaSeconds = static_cast<float>(static_cast<double>(Now - m_QmSelfKillWallClockLastTime) / static_cast<double>(time_freq()));
	m_QmSelfKillWallClockLastTime = Now;
	if(!m_QmSelfKillProtection.Update(DeltaSeconds))
		return;
	// 自动开启进入拦截态，回显一次让玩家知道 K 键已被接管；
	// 不写回 qm_self_kill_enabled，重启后不会"自己开着"。
	char aBuf[256];
	str_copy(aBuf, Localize("Self-kill protection enabled automatically"), sizeof(aBuf));
	if(!m_QmHudNotifications.QueueEcho(aBuf, g_Config.m_ClMessageClientColor))
		dbg_msg("client", "%s", aBuf);
}

// 进入/离开对局：进入时按配置默认值重新开始，离开时回到默认值，
// 避免上一局自动开启的状态漏到下一局的开局瞬间。
void CGameClient::ResetQmSelfKillProtectionRound(bool InRound)
{
	m_QmSelfKillProtection.Configure(g_Config.m_QmSelfKillEnabled != 0, g_Config.m_QmSelfKillAutoDelay * 60);
	// 进出对局都从零开始计，避免把上一段的时间带进这一局的开头。
	m_QmSelfKillWallClockLastTime = 0;
	if(InRound)
		m_QmSelfKillProtection.BeginRound();
	else
		m_QmSelfKillProtection.EndRound();
}

void CGameClient::ConReadyChange7(IConsole::IResult *pResult, void *pUserData)
{
	CGameClient *pClient = static_cast<CGameClient *>(pUserData);
	if(pClient->Client()->State() == IClient::STATE_ONLINE)
		pClient->SendReadyChange7();
}

void CGameClient::ConQmSponsorNudgePreview(IConsole::IResult *pResult, void *pUserData)
{
	static_cast<CGameClient *>(pUserData)->ShowSponsorNudgePreview();
}

void CGameClient::ConchainLanguageUpdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CGameClient *pThis = static_cast<CGameClient *>(pUserData);
	const bool HasArgument = pResult->NumArguments() != 0;
	char aRequestedLanguage[IO_MAX_PATH_LENGTH];
	char aPreviousLanguage[IO_MAX_PATH_LENGTH];
	str_copy(aPreviousLanguage, g_Config.m_ClLanguagefile, sizeof(aPreviousLanguage));
	if(HasArgument)
		str_copy(aRequestedLanguage, pResult->GetString(0), sizeof(aRequestedLanguage));
	pfnCallback(pResult, pCallbackUserData);
	const bool Changed = pThis->CanRunRuntimeConfigConchainEffects() && HasArgument && str_comp(aRequestedLanguage, aPreviousLanguage) != 0;
	if(Changed)
	{
		pThis->OnLanguageChange();
	}
}

void CGameClient::ConchainSpecialInfoupdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CGameClient *pThis = static_cast<CGameClient *>(pUserData);
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments() && pThis->CanRunRuntimeConfigConchainEffects())
		pThis->SendInfo(false);
}

void CGameClient::ConchainSpecialDummyInfoupdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CGameClient *pThis = static_cast<CGameClient *>(pUserData);
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments() && pThis->CanRunRuntimeConfigConchainEffects())
		pThis->SendDummyInfo(false);
}

void CGameClient::ConchainSpecialDummy(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CGameClient *pThis = static_cast<CGameClient *>(pUserData);
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments() && pThis->CanRunRuntimeConfigConchainEffects())
	{
		if(g_Config.m_ClDummy && !pThis->m_pClient->DummyConnected())
			g_Config.m_ClDummy = 0;
	}
}

IGameClient *CreateGameClient()
{
	return new CGameClient();
}

const CTuningParams &CGameClient::HookCollTuning(int ClientId) const
{
	const int Active = g_Config.m_ClDummy;
	const bool IsPredicted = ClientId >= 0 && ClientId < MAX_CLIENTS && m_aClients[ClientId].m_IsPredicted;
	const auto Source = QmHookCollTuningClient(IsPredicted, ClientId, m_aLocalIds[Active]);
	return Source ? m_aClients[*Source].m_Predicted.m_Tuning : m_aTuning[Active];
}

vec2 CGameClient::HookCollTargetPosition(int ClientId, float Intra) const
{
	const auto &Character = m_Snap.m_aCharacters[ClientId];
	return mix(vec2(Character.m_Prev.m_X, Character.m_Prev.m_Y), vec2(Character.m_Cur.m_X, Character.m_Cur.m_Y), Intra);
}

void CGameClient::UpdateHookCollTargets()
{
	m_HookCollCandidates.Reset();
	m_HookCollSpatialIndex.Reset();
	// 每渲染帧刷新一次：这些取值在两次 OnRender 之间不会变化，而模拟循环会重复读取上万次。
	const float Intra = Client()->IntraGameTick(g_Config.m_ClDummy);
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		const CClientData &Data = m_aClients[i];
		SHookCollTarget &Target = m_aHookCollTargets[i];
		Target.m_Valid = Data.m_Active && m_Snap.m_aCharacters[i].m_Active;
		Target.m_Super = Data.m_Super;
		Target.m_Solo = Data.m_Solo;
		Target.m_HookHitDisabled = Data.m_HookHitDisabled;
		// 练习参与者不在服务器快照时间线上：位置取分支世界的渲染坐标，
		// solo 取分支队伍状态。否则辅助线对着另一条时间线的位置做碰撞，
		// 会从画面里紧挨着的分身身上直接穿过去，颜色也不会切到 Tee 命中色。
		vec2 PracticePos;
		bool PracticeSuper;
		bool PracticeHookHitDisabled;
		if(m_FastPractice.ResolvePracticeHookCollTarget(i, PracticePos, Target.m_Solo, PracticeSuper, PracticeHookHitDisabled))
		{
			Target.m_Valid = true;
			Target.m_Pos = PracticePos;
			Target.m_Super = PracticeSuper;
			Target.m_HookHitDisabled = PracticeHookHitDisabled;
			continue;
		}
		Target.m_Pos = HookCollTargetPosition(i, Intra);
	}
}

int CGameClient::IntersectCharacter(vec2 HookPos, vec2 NewPos, vec2 &NewPos2, int OwnId, vec2 *pPlayerPosition)
{
	const SHookCollTarget &OwnTarget = m_aHookCollTargets[OwnId];

	const auto &vCandidates = m_HookCollCandidates.Get(OwnId, [&](int Id) {
		const SHookCollTarget &Target = m_aHookCollTargets[Id];
		if(!Target.m_Valid)
			return false;
		const bool IsOneSuper = Target.m_Super || OwnTarget.m_Super;
		const bool IsOneSolo = Target.m_Solo || OwnTarget.m_Solo;
		return IsOneSuper || (m_Teams.SameTeam(Id, OwnId) && !IsOneSolo && !OwnTarget.m_HookHitDisabled);
	});
	const float Radius = QmHookCollTargetRadius;
	const auto PositionOf = [&](int Id) { return m_aHookCollTargets[Id].m_Pos; };
	const SQmHookCollSegment Segment(HookPos, NewPos, Radius);
	const auto &vNearby = m_HookCollSpatialIndex.GetCandidates(Segment, vCandidates, PositionOf, [&](int Id) { return m_aHookCollTargets[Id].m_Valid; });
	return QmIntersectHookCollTargets(Segment, NewPos2, vNearby, PositionOf, Radius, pPlayerPosition);
}

ColorRGBA CalculateNameColor(ColorHSLA TextColorHSL)
{
	return color_cast<ColorRGBA>(ColorHSLA(TextColorHSL.h, TextColorHSL.s * 0.68f, TextColorHSL.l * 0.81f));
}

void CGameClient::UpdateLocalTuning()
{
	m_GameWorld.m_WorldConfig.m_UseTuneZones = m_GameInfo.m_PredictDDRaceTiles;

	// always update default tune zone, even without character
	if(!m_GameWorld.m_WorldConfig.m_UseTuneZones)
		m_GameWorld.TuningList()[0] = m_aTuning[g_Config.m_ClDummy];

	if(!m_Snap.m_pLocalCharacter && !m_Snap.m_pSpectatorInfo)
		return;

	vec2 LocalPos = m_Snap.m_pLocalCharacter ? vec2(m_Snap.m_pLocalCharacter->m_X, m_Snap.m_pLocalCharacter->m_Y) : vec2(m_Snap.m_pSpectatorInfo->m_X, m_Snap.m_pSpectatorInfo->m_Y);

	// update the tuning at the local position with the latest tunings received before the new snapshot
	if(m_GameWorld.m_WorldConfig.m_UseTuneZones)
	{
		const int LocalClientId = m_Snap.m_LocalClientId;
		const bool HasTuneZoneOverride = LocalClientId >= 0 && LocalClientId < MAX_CLIENTS &&
						 m_Snap.m_aCharacters[LocalClientId].m_HasExtendedData &&
						 m_Snap.m_aCharacters[LocalClientId].m_ExtendedData.m_TuneZoneOverride != TuneZone::OVERRIDE_NONE;
		int TuneZone = HasTuneZoneOverride ?
				       m_Snap.m_aCharacters[LocalClientId].m_ExtendedData.m_TuneZoneOverride :
				       Collision()->IsTune(Collision()->GetMapIndex(LocalPos));
		if(!HasTuneZoneOverride && TuneZone == 0)
			TuneZone = Collision()->GetQmAxiomQuadTuneZone(LocalPos);

		if(TuneZone != m_aLocalTuneZone[g_Config.m_ClDummy])
		{
			// our tunezone changed, expecting tuning message
			m_aLocalTuneZone[g_Config.m_ClDummy] = m_aExpectingTuningForZone[g_Config.m_ClDummy] = TuneZone;
			m_aExpectingTuningSince[g_Config.m_ClDummy] = 0;
		}

		// tunezone could have changed, send dummy tuning to demo
		if(m_ActiveRecordings.any() && m_IsDummySwapping && m_aLocalTuneZone[0] != m_aLocalTuneZone[1])
		{
			CMsgPacker Msg(NETMSGTYPE_SV_TUNEPARAMS);
			int *pParams = (int *)&m_aTuning[g_Config.m_ClDummy];
			for(unsigned i = 0; i < sizeof(m_aTuning[0]) / sizeof(int); i++)
				Msg.AddInt(pParams[i]);
			Client()->SendMsgActive(&Msg, MSGFLAG_RECORD | MSGFLAG_NOSEND);
		}

		if(m_aExpectingTuningForZone[g_Config.m_ClDummy] >= 0)
		{
			if(m_aReceivedTuning[g_Config.m_ClDummy])
			{
				TuningList()[m_aExpectingTuningForZone[g_Config.m_ClDummy]] = m_aTuning[g_Config.m_ClDummy];
				m_GameWorld.TuningList()[m_aExpectingTuningForZone[g_Config.m_ClDummy]] = m_aTuning[g_Config.m_ClDummy];
				m_aReceivedTuning[g_Config.m_ClDummy] = false;
				m_aExpectingTuningForZone[g_Config.m_ClDummy] = -1;
			}
			else if(m_aExpectingTuningSince[g_Config.m_ClDummy] >= 5)
			{
				// if we are expecting tuning for more than 10 snaps (less than a quarter of a second)
				// it is probably dropped or it was received out of order
				// or applied to another tunezone.
				// we need to fallback to current tuning to fix ourselves.
				m_aExpectingTuningForZone[g_Config.m_ClDummy] = -1;
				m_aExpectingTuningSince[g_Config.m_ClDummy] = 0;
				m_aReceivedTuning[g_Config.m_ClDummy] = false;
				log_debug("tunezone", "the tuning was missed");
			}
			else
			{
				// if we are expecting tuning and have not received one yet.
				// do not update any tuning, so we don't apply it to the wrong tunezone.
				log_debug("tunezone", "waiting for tuning for zone %d", m_aExpectingTuningForZone[g_Config.m_ClDummy]);
				m_aExpectingTuningSince[g_Config.m_ClDummy]++;
			}
		}
		else
		{
			// if we have processed what we need, and the tuning is still wrong due to out of order message
			// fix our tuning by using the current one
			m_GameWorld.TuningList()[TuneZone] = m_aTuning[g_Config.m_ClDummy];
			m_aExpectingTuningSince[g_Config.m_ClDummy] = 0;
			m_aReceivedTuning[g_Config.m_ClDummy] = false;
		}
	}
}

void CGameClient::UpdatePrediction()
{
	CQmAxiomQuadTimeScope QuadTime(m_Collision, Client()->GameTick(g_Config.m_ClDummy), Client()->GameTickSpeed());
	m_GameWorld.m_WorldConfig.m_IsVanilla = m_GameInfo.m_PredictVanilla;
	m_GameWorld.m_WorldConfig.m_IsDDRace = m_GameInfo.m_PredictDDRace;
	m_GameWorld.m_WorldConfig.m_IsFNG = m_GameInfo.m_PredictFNG;
	m_GameWorld.m_WorldConfig.m_PredictDDRace = m_GameInfo.m_PredictDDRace;
	m_GameWorld.m_WorldConfig.m_PredictTiles = m_GameInfo.m_PredictDDRace && m_GameInfo.m_PredictDDRaceTiles;
	m_GameWorld.m_WorldConfig.m_PredictFreeze = g_Config.m_ClPredictFreeze;
	m_GameWorld.m_WorldConfig.m_PredictWeapons = AntiPingWeapons();
	m_GameWorld.m_WorldConfig.m_PredictEvents = g_Config.m_ClPredictEvents && m_GameInfo.m_PredictEvents;
	m_GameWorld.m_WorldConfig.m_OldLaser = m_GameInfo.m_OldLaser;
	m_GameWorld.m_WorldConfig.m_PredictTeleport = false;
	m_GameWorld.m_WorldConfig.m_BugDDRaceInput = m_GameInfo.m_BugDDRaceInput;
	m_GameWorld.m_WorldConfig.m_NoWeakHookAndBounce = m_GameInfo.m_NoWeakHookAndBounce;

	if(!m_Snap.m_pLocalCharacter)
	{
		if(CCharacter *pLocalChar = m_GameWorld.GetCharacterById(m_Snap.m_LocalClientId))
			pLocalChar->Destroy();
		return;
	}

	if(m_Snap.m_pLocalCharacter->m_AmmoCount > 0 && m_Snap.m_pLocalCharacter->m_Weapon != WEAPON_NINJA)
		m_GameWorld.m_WorldConfig.m_InfiniteAmmo = false;
	m_GameWorld.m_WorldConfig.m_IsSolo = !m_Snap.m_aCharacters[m_Snap.m_LocalClientId].m_HasExtendedData && !m_aTuning[g_Config.m_ClDummy].m_PlayerCollision && !m_aTuning[g_Config.m_ClDummy].m_PlayerHooking;

	CCharacter *pLocalChar = m_GameWorld.GetCharacterById(m_Snap.m_LocalClientId);
	CCharacter *pDummyChar = nullptr;
	if(PredictDummy())
		pDummyChar = m_GameWorld.GetCharacterById(m_aLocalIds[!g_Config.m_ClDummy]);

	// update strong and weak hook
	if(pLocalChar && !m_Snap.m_SpecInfo.m_Active && Client()->State() != IClient::STATE_DEMOPLAYBACK && (m_aTuning[g_Config.m_ClDummy].m_PlayerCollision || m_aTuning[g_Config.m_ClDummy].m_PlayerHooking))
	{
		if(m_Snap.m_aCharacters[m_Snap.m_LocalClientId].m_HasExtendedData)
		{
			int aIds[MAX_CLIENTS];
			for(int &Id : aIds)
				Id = -1;
			for(int i = 0; i < MAX_CLIENTS; i++)
				if(CCharacter *pChar = m_GameWorld.GetCharacterById(i))
					aIds[pChar->GetStrongWeakId()] = i;
			for(int Id : aIds)
				if(Id >= 0)
					m_CharOrder.GiveStrong(Id);
		}
		else
		{
			// manual detection
			DetectStrongHook();
		}
		for(int i : m_CharOrder.m_Ids)
		{
			if(CCharacter *pChar = m_GameWorld.GetCharacterById(i))
			{
				m_GameWorld.RemoveEntity(pChar);
				m_GameWorld.InsertEntity(pChar);
			}
		}
	}

	// advance the gameworld to the current gametick
	if(pLocalChar && absolute(m_GameWorld.GameTick() - Client()->GameTick(g_Config.m_ClDummy)) < Client()->GameTickSpeed())
	{
		for(int Tick = m_GameWorld.GameTick() + 1; Tick <= Client()->GameTick(g_Config.m_ClDummy); Tick++)
		{
			m_Collision.SetQmAxiomQuadTick(Tick, Client()->GameTickSpeed());
			CNetObj_PlayerInput *pInput = (CNetObj_PlayerInput *)Client()->GetInput(Tick);
			CNetObj_PlayerInput *pDummyInput = nullptr;
			if(pDummyChar)
				pDummyInput = (CNetObj_PlayerInput *)Client()->GetInput(Tick, 1);
			if(pInput)
				pLocalChar->OnDirectInput(pInput);
			if(pDummyInput)
				pDummyChar->OnDirectInput(pDummyInput);

			ApplyPreInputs(Tick, true, m_GameWorld);

			m_GameWorld.m_GameTick = Tick;
			if(pInput)
				pLocalChar->OnPredictedInput(pInput);
			if(pDummyInput)
				pDummyChar->OnPredictedInput(pDummyInput);

			ApplyPreInputs(Tick, false, m_GameWorld);

			m_GameWorld.Tick();

			for(int i = 0; i < MAX_CLIENTS; i++)
				if(CCharacter *pChar = m_GameWorld.GetCharacterById(i))
				{
					m_aClients[i].m_aPredPos[Tick % 200] = pChar->Core()->m_Pos;
					m_aClients[i].m_aPredTick[Tick % 200] = Tick;
				}
		}
	}
	else
	{
		// skip to current gametick
		m_GameWorld.m_GameTick = Client()->GameTick(g_Config.m_ClDummy);
		if(pLocalChar)
			if(CNetObj_PlayerInput *pInput = (CNetObj_PlayerInput *)Client()->GetInput(Client()->GameTick(g_Config.m_ClDummy)))
				pLocalChar->SetInput(pInput);
		if(pDummyChar)
			if(CNetObj_PlayerInput *pInput = (CNetObj_PlayerInput *)Client()->GetInput(Client()->GameTick(g_Config.m_ClDummy), 1))
				pDummyChar->SetInput(pInput);
	}

	for(int i = 0; i < MAX_CLIENTS; i++)
		if(CCharacter *pChar = m_GameWorld.GetCharacterById(i))
		{
			m_aClients[i].m_aPredPos[Client()->GameTick(g_Config.m_ClDummy) % 200] = pChar->Core()->m_Pos;
			m_aClients[i].m_aPredTick[Client()->GameTick(g_Config.m_ClDummy) % 200] = Client()->GameTick(g_Config.m_ClDummy);
		}

	// update the local gameworld with the new snapshot
	m_GameWorld.NetObjBegin(m_Teams, m_Snap.m_LocalClientId);

	for(int i = 0; i < MAX_CLIENTS; i++)
		if(m_Snap.m_aCharacters[i].m_Active)
		{
			bool IsLocal = (i == m_Snap.m_LocalClientId || (PredictDummy() && i == m_aLocalIds[!g_Config.m_ClDummy]));
			int GameTeam = IsTeamPlay() ? m_aClients[i].m_Team : i;
			m_GameWorld.NetCharAdd(i, &m_Snap.m_aCharacters[i].m_Cur,
				m_Snap.m_aCharacters[i].m_HasExtendedData ? &m_Snap.m_aCharacters[i].m_ExtendedData : nullptr,
				GameTeam, IsLocal, false);
		}

	for(const CSnapEntities &EntData : SnapEntities())
		m_GameWorld.NetObjAdd(EntData.m_Item.m_Id, EntData.m_Item.m_Type, EntData.m_Item.m_pData, EntData.m_pDataEx);

	if(m_GameWorld.NetObjEnd())
		return;

	// 源世界已清理。撤销旧预测和本轮写入的平滑采样，镜头和绘制回退到服务器快照。
	m_PredictedTick = PREDICTION_SNAPSHOT_UNAVAILABLE;
	m_NewPredictedTick = false;
	m_PredictedDummyId = -1;
	Client()->m_IsLocalFrozen = false;
	m_GameWorld.m_PredictedEvents.clear();
	DiscardPredictionWorld(m_PredictedWorld);
	DiscardPredictionWorld(m_PrevPredictedWorld);
	DiscardPredictionWorld(m_RegularPredictedWorld);
	DiscardPredictionWorld(m_PrevRegularPredictedWorld);
	DiscardPredictionWorld(m_ExtraPredictedWorld);
	DiscardPredictionWorld(m_PredSmoothingWorld);
	m_PredictedChar.Reset();
	m_PredictedPrevChar.Reset();
	std::fill(std::begin(m_aLastActive), std::end(m_aLastActive), false);
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		const auto &Character = m_Snap.m_aCharacters[i];
		const vec2 SnapshotPos = Character.m_Active ? vec2(Character.m_Cur.m_X, Character.m_Cur.m_Y) : vec2(0.0f, 0.0f);
		ResetPredictionSamples(m_aClients[i], SnapshotPos);
	}
}

void CGameClient::UpdateSpectatorCursor()
{
	int CursorOwnerId = m_Snap.m_LocalClientId;
	if(m_Snap.m_SpecInfo.m_Active)
	{
		CursorOwnerId = m_Snap.m_SpecInfo.m_SpectatorId;
	}

	if(CursorOwnerId != m_CursorInfo.m_CursorOwnerId)
	{
		// reset cursor sample count upon changing spectating character
		m_CursorInfo.m_NumSamples = 0;
		m_CursorInfo.m_CursorOwnerId = CursorOwnerId;
	}

	if(m_MultiViewActivated || CursorOwnerId < 0 || CursorOwnerId >= MAX_CLIENTS)
	{
		// do not show spec cursor in multi-view
		m_CursorInfo.m_Available = false;
		m_CursorInfo.m_NumSamples = 0;
		return;
	}

	const CSnapState::CCharacterInfo &CharInfo = m_Snap.m_aCharacters[CursorOwnerId];
	const CClientData &CursorOwnerClient = m_aClients[CursorOwnerId];
	if(!CharInfo.m_HasExtendedDisplayInfo || !CursorOwnerClient.m_Active || (!g_Config.m_Debug && CursorOwnerClient.m_Paused))
	{
		// hide cursor when the spectating player is paused
		m_CursorInfo.m_Available = false;
		m_CursorInfo.m_NumSamples = 0;
		return;
	}

	m_CursorInfo.m_Available = true;
	m_CursorInfo.m_Position = CursorOwnerClient.m_RenderPos;
	m_CursorInfo.m_Weapon = CharInfo.m_Cur.m_Weapon;

	const vec2 Target = vec2(CharInfo.m_ExtendedData.m_TargetX, CharInfo.m_ExtendedData.m_TargetY);

	if(Client()->State() == IClient::STATE_DEMOPLAYBACK && DemoPlayer()->BaseInfo()->m_Paused)
	{
		m_CursorInfo.m_CursorOwnerId = -1;
		m_CursorInfo.m_NumSamples = 0;
		const vec2 TargetNew = vec2(CharInfo.m_ExtendedData.m_TargetX, CharInfo.m_ExtendedData.m_TargetY);
		if(CharInfo.m_pPrevExtendedData)
		{
			const vec2 TargetOld = vec2(CharInfo.m_pPrevExtendedData->m_TargetX, CharInfo.m_pPrevExtendedData->m_TargetY);
			m_CursorInfo.m_Target = mix(TargetOld, TargetNew, Client()->IntraGameTick(g_Config.m_ClDummy));
		}
		else
		{
			m_CursorInfo.m_Target = TargetNew;
		}
	}
	else
	{
		// interpolate cursor positions
		const double Tick = Client()->GameTick(g_Config.m_ClDummy);
		m_CursorInfo.m_NumSamples = std::clamp(m_CursorInfo.m_NumSamples, 0, CCursorInfo::CURSOR_SAMPLES);

		const bool HasSample = m_CursorInfo.m_NumSamples > 0;
		const vec2 LastInput = HasSample ? m_CursorInfo.m_aTargetSamplesData[m_CursorInfo.m_NumSamples - 1] : vec2(0.0f, 0.0f);
		const double LastTime = HasSample ? m_CursorInfo.m_aTargetSamplesTime[m_CursorInfo.m_NumSamples - 1] : 0.0;
		bool NewSample = LastInput != Target || LastTime + CCursorInfo::REST_THRESHOLD < Tick;

		if(LastTime > Tick)
		{
			// clear samples when time flows backwards
			m_CursorInfo.m_NumSamples = 0;
			NewSample = true;
		}

		if(m_CursorInfo.m_NumSamples == 0)
		{
			m_CursorInfo.m_aTargetSamplesTime[0] = Tick - CCursorInfo::INTERP_DELAY;
			m_CursorInfo.m_aTargetSamplesData[0] = Target;
			m_CursorInfo.m_NumSamples = 1;
		}

		if(NewSample && (m_CursorInfo.m_aTargetSamplesTime[m_CursorInfo.m_NumSamples - 1] != Tick ||
					m_CursorInfo.m_aTargetSamplesData[m_CursorInfo.m_NumSamples - 1] != Target))
		{
			if(m_CursorInfo.m_NumSamples == CCursorInfo::CURSOR_SAMPLES)
			{
				m_CursorInfo.m_NumSamples--;
				mem_move(m_CursorInfo.m_aTargetSamplesTime, m_CursorInfo.m_aTargetSamplesTime + 1, m_CursorInfo.m_NumSamples * sizeof(double));
				mem_move(m_CursorInfo.m_aTargetSamplesData, m_CursorInfo.m_aTargetSamplesData + 1, m_CursorInfo.m_NumSamples * sizeof(vec2));
			}
			m_CursorInfo.m_aTargetSamplesTime[m_CursorInfo.m_NumSamples] = Tick;
			m_CursorInfo.m_aTargetSamplesData[m_CursorInfo.m_NumSamples] = Target;
			m_CursorInfo.m_NumSamples++;
		}

		// using double to avoid precision loss when converting int tick to decimal type
		const double DisplayTime = Tick - CCursorInfo::INTERP_DELAY + double(Client()->IntraGameTickSincePrev(g_Config.m_ClDummy));
		double aTime[CCursorInfo::SAMPLE_FRAME_WINDOW];
		vec2 aData[CCursorInfo::SAMPLE_FRAME_WINDOW];

		// find the available sample timing
		int Index = m_CursorInfo.m_NumSamples;
		for(int i = 0; i < m_CursorInfo.m_NumSamples; i++)
		{
			if(m_CursorInfo.m_aTargetSamplesTime[i] > DisplayTime)
			{
				Index = i;
				break;
			}
		}

		for(int i = 0; i < CCursorInfo::SAMPLE_FRAME_WINDOW; i++)
		{
			const int Offset = i - CCursorInfo::SAMPLE_FRAME_OFFSET;
			const int SampleIndex = Index + Offset;
			if(SampleIndex < 0)
			{
				aTime[i] = m_CursorInfo.m_aTargetSamplesTime[0] + CCursorInfo::REST_THRESHOLD * Offset;
				aData[i] = m_CursorInfo.m_aTargetSamplesData[0];
			}
			else if(SampleIndex >= m_CursorInfo.m_NumSamples)
			{
				aTime[i] = m_CursorInfo.m_aTargetSamplesTime[m_CursorInfo.m_NumSamples - 1] + CCursorInfo::REST_THRESHOLD * (Offset + 1);
				aData[i] = m_CursorInfo.m_aTargetSamplesData[m_CursorInfo.m_NumSamples - 1];
			}
			else
			{
				aTime[i] = m_CursorInfo.m_aTargetSamplesTime[SampleIndex];
				aData[i] = m_CursorInfo.m_aTargetSamplesData[SampleIndex];
			}
		}

		m_CursorInfo.m_Target = mix_polynomial(aTime, aData, CCursorInfo::SAMPLE_FRAME_WINDOW, DisplayTime, vec2(0.0f, 0.0f));
	}

	vec2 TargetCameraOffset(0, 0);
	float l = length(m_CursorInfo.m_Target);

	if(l > 0.0001f) // make sure that this isn't 0
	{
		float OffsetAmount = maximum(l - m_Snap.m_SpecInfo.m_Deadzone, 0.0f) * (m_Snap.m_SpecInfo.m_FollowFactor / 100.0f);
		TargetCameraOffset = normalize(m_CursorInfo.m_Target) * OffsetAmount;
	}

	// if we are in auto spec mode, use camera zoom to smooth out cursor transitions
	const float Zoom = (m_Camera.m_Zooming && m_Camera.m_AutoSpecCameraZooming) ? m_Camera.m_Zoom : m_Snap.m_SpecInfo.m_Zoom;
	m_CursorInfo.m_WorldTarget = m_CursorInfo.m_Position + (m_CursorInfo.m_Target - TargetCameraOffset) * Zoom + TargetCameraOffset;
}

void CGameClient::UpdateRenderedCharacters()
{
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		// 练习参与者不随服务器世界失活：快照里的死亡、暂停或短暂离线只描述主世界，
		// 分支世界仍在模拟这名 tee。照常发布渲染数据，否则画面上人会消失、碰撞体还在。
		CCharacter *pPracticeChar = m_FastPractice.ResolvePracticeCharacter(i);
		if(!m_Snap.m_aCharacters[i].m_Active && pPracticeChar == nullptr)
			continue;
		if(m_Snap.m_aCharacters[i].m_Active)
		{
			m_aClients[i].m_RenderCur = m_Snap.m_aCharacters[i].m_Cur;
			m_aClients[i].m_RenderPrev = m_Snap.m_aCharacters[i].m_Prev;
		}
		m_aClients[i].m_IsPredicted = false;
		m_aClients[i].m_IsPredictedLocal = false;
		vec2 UnpredPos = mix(
			vec2(m_Snap.m_aCharacters[i].m_Prev.m_X, m_Snap.m_aCharacters[i].m_Prev.m_Y),
			vec2(m_Snap.m_aCharacters[i].m_Cur.m_X, m_Snap.m_aCharacters[i].m_Cur.m_Y),
			Client()->IntraGameTick(g_Config.m_ClDummy));
		vec2 Pos = UnpredPos;
		CCharacter *pChar = m_PredictedWorld.GetCharacterById(i);

		// TClient
		if(i == m_Snap.m_LocalClientId)
			Client()->m_IsLocalFrozen = pChar && pChar->m_FreezeTime > 0;

		const bool IsPracticeParticipant = m_FastPractice.Enabled() && m_FastPractice.IsPracticeParticipant(i);
		const bool IsDummy = PredictDummy() && i == m_aLocalIds[!g_Config.m_ClDummy];
		bool AntiPingPlayer = AntiPingPlayers() == 1 || (AntiPingPlayers() >= 2 && (IsDummy || (pChar && pChar->IsInterfering())));
		if(Predict() && (i == m_Snap.m_LocalClientId || IsPracticeParticipant || (AntiPingPlayer && !IsOtherTeam(i))) && pChar)
		{
			m_aClients[i].m_Predicted.Write(&m_aClients[i].m_RenderCur);
			m_aClients[i].m_PrevPredicted.Write(&m_aClients[i].m_RenderPrev);

			m_aClients[i].m_IsPredicted = true;

			// 武器与挥锤相位不在核心字段里，Write 不会带上；练习参与者的这两项
			// 必须来自分支角色。旁观/暂停时反向预测不再接管，否则渲染会一直沿用
			// 服务器快照里的武器（分身从锤子跳成手枪）。
			if(IsPracticeParticipant)
			{
				if(pPracticeChar)
				{
					m_aClients[i].m_RenderCur.m_Weapon = pPracticeChar->GetActiveWeapon();
					m_aClients[i].m_RenderPrev.m_Weapon = pPracticeChar->GetActiveWeapon();
					m_aClients[i].m_RenderCur.m_AttackTick = pPracticeChar->GetAttackTick();
				}
			}

			Pos = mix(
				vec2(m_aClients[i].m_RenderPrev.m_X, m_aClients[i].m_RenderPrev.m_Y),
				vec2(m_aClients[i].m_RenderCur.m_X, m_aClients[i].m_RenderCur.m_Y),
				m_aClients[i].m_IsPredicted ? Client()->PredIntraGameTick(g_Config.m_ClDummy) : Client()->IntraGameTick(g_Config.m_ClDummy));

			if(IsPracticeParticipant)
			{
				if(m_TClient.IsFastInputActive() && (i == m_Snap.m_LocalClientId || EffectiveFastInputOthers(this)))
					Pos = GetFastInputPos(i);
			}
			else if(g_Config.m_QmRemoveAnti)
			{
				Pos = GetFreezePos(i);
			}
			else if(m_TClient.IsFastInputActive() && (i == m_Snap.m_LocalClientId || (PredictDummy() && i == m_aLocalIds[!g_Config.m_ClDummy])))
			{
				Pos = GetFastInputPos(i);
			}

			if(i == m_Snap.m_LocalClientId || IsPracticeParticipant || (PredictDummy() && i == m_aLocalIds[!g_Config.m_ClDummy]))
			{
				m_aClients[i].m_IsPredictedLocal = true;
				if(AntiPingGunfire() && ((pChar->m_NinjaJetpack && pChar->m_FreezeTime == 0) || m_Snap.m_aCharacters[i].m_Cur.m_Weapon != WEAPON_NINJA || m_Snap.m_aCharacters[i].m_Cur.m_Weapon == m_aClients[i].m_Predicted.m_ActiveWeapon))
				{
					m_aClients[i].m_RenderCur.m_AttackTick = pChar->GetAttackTick();
					if(m_Snap.m_aCharacters[i].m_Cur.m_Weapon != WEAPON_NINJA && !(pChar->m_NinjaJetpack && pChar->Core()->m_ActiveWeapon == WEAPON_GUN))
						m_aClients[i].m_RenderCur.m_Weapon = m_aClients[i].m_Predicted.m_ActiveWeapon;
				}
			}
			else
			{
				// use unpredicted values for other players
				m_aClients[i].m_RenderPrev.m_Angle = m_Snap.m_aCharacters[i].m_Prev.m_Angle;
				m_aClients[i].m_RenderCur.m_Angle = m_Snap.m_aCharacters[i].m_Cur.m_Angle;

				if(g_Config.m_ClAntiPingSmooth)
					Pos = GetSmoothPos(i);

				if(g_Config.m_QmAntiPingImproved && m_aClients[i].m_ValidAntipingSmooth)
					Pos = mix(m_aClients[i].m_PrevImprovedPredPos, m_aClients[i].m_ImprovedPredPos, Client()->PredIntraGameTick(g_Config.m_ClDummy));

				if(g_Config.m_QmRemoveAnti && m_pClient->m_IsLocalFrozen)
					Pos = GetFreezePos(i);
				else if(m_TClient.IsFastInputActive() && EffectiveFastInputOthers(this) && !g_Config.m_QmAntiPingImproved)
					Pos = GetFastInputPos(i);

				if(g_Config.m_QmShowOthersGhosts && g_Config.m_QmSwapGhosts && !(m_aClients[i].m_FreezeEnd > 0 && g_Config.m_QmHideFrozenGhosts))
					Pos = UnpredPos;

				if(g_Config.m_QmUnpredOthersInFreeze && Client()->m_IsLocalFrozen)
					Pos = UnpredPos;
			}
		}
		// 练习中旁观时常规预测停摆，但分支世界仍是权威：参与者的渲染核心
		// 切回分支世界，镜头跟随与画面才落在练习位置而不是服务器位置。
		if(IsPracticeParticipant && !Predict())
		{
			const CCharacterCore *pPracticeCore = nullptr;
			int PracticeTick = 0;
			if(m_FastPractice.ResolvePracticeCharacterCore(i, &pPracticeCore, PracticeTick) && pPracticeCore)
			{
				m_aClients[i].m_Predicted = *pPracticeCore;
				m_aClients[i].m_PrevPredicted = *pPracticeCore;
				pPracticeCore->Write(&m_aClients[i].m_RenderCur);
				pPracticeCore->Write(&m_aClients[i].m_RenderPrev);
				m_aClients[i].m_IsPredicted = true;
				m_aClients[i].m_IsPredictedLocal = true;
				Pos = pPracticeCore->m_Pos;
				// 武器与挥锤相位不在核心字段里：旁观时反向预测（AntiPingGunfire）
				// 不再接管，RenderCur 会保留服务器快照里的武器，分身会从锤子跳成手枪。
				if(pPracticeChar)
				{
					m_aClients[i].m_RenderCur.m_Weapon = pPracticeChar->GetActiveWeapon();
					m_aClients[i].m_RenderPrev.m_Weapon = pPracticeChar->GetActiveWeapon();
					m_aClients[i].m_RenderCur.m_AttackTick = pPracticeChar->GetAttackTick();
				}
			}
		}
		if(IsPracticeParticipant)
		{
			// 表情同样来自服务器快照，但练习输入锁会让服务器把参与者长期判成 AFK，
			// 快照就固定返回眨眼。渲染统一在预测/旁观数据写完之后覆盖，所有路径一致。
			const bool ServerActive = m_Snap.m_aCharacters[i].m_Active;
			const int ServerEmote = ServerActive ? m_Snap.m_aCharacters[i].m_Cur.m_Emote : -1;
			const int Emote = m_FastPractice.ResolvePracticeEyeEmote(i, ServerEmote, ServerActive, m_aClients[i].m_Afk);
			m_aClients[i].m_RenderCur.m_Emote = Emote;
			m_aClients[i].m_RenderPrev.m_Emote = Emote;
			// 冻结状态也只有分支世界知道：快照里的 FreezeEnd 属于服务器时间线。
			// players/hud 在渲染阶段统一读 ClientData，因此在这里覆盖一次，冻结隐身、
			// 解冻进度与 HUD 计数才会和分支里的实际碰撞状态一致。
			if(pPracticeChar)
			{
				const CCharacterCore *pCore = pPracticeChar->Core();
				m_aClients[i].m_FreezeEnd = pCore->m_FreezeEnd;
				m_aClients[i].m_DeepFrozen = pCore->m_DeepFrozen;
				m_aClients[i].m_LiveFrozen = pCore->m_LiveFrozen;
			}
		}
		m_aClients[i].m_RenderPos = Pos;
		if(Predict() && i == m_Snap.m_LocalClientId)
			m_LocalCharacterPos = Pos;
	}
}

void CGameClient::HandlePredictedEvents(const int Tick)
{
	// 与查看模式回放、练习录制共用同一份音效门控：三处判定一致，
	// 同一条线路才不会在游玩/练习/回放里播出不同的声音。
	const SQmFocusModeDecisions Focus = GetQmFocusModeDecisions();

	QmProcessPredictedEvents(m_PredictedWorld.m_PredictedEvents, Tick, Client()->GameTickSpeed(), [this, &Focus](const CGameWorld::CPredictedEvent &Event) {
		if(Event.m_EventId == NETEVENTTYPE_SOUNDWORLD)
		{
			if(!QmShouldPlayWorldSound(Event.m_ExtraInfo, g_Config.m_SndGame, Focus.m_AirJump.m_PlaySound,
				   Focus.m_PlayDeathOrSpawnSound, m_GameInfo.m_RaceSounds, g_Config.m_SndGun, g_Config.m_SndLongPain))
				return false;
			if(g_Config.m_DbgPredictEvents)
				dbg_msg("pred_event", "predict-play sound=%d tick=%d pos=%.1f,%.1f", Event.m_ExtraInfo, Event.m_Tick, Event.m_Pos.x, Event.m_Pos.y);
			m_Sounds.PlayAt(CSounds::CHN_WORLD, Event.m_ExtraInfo, 1.0f, Event.m_Pos);
		}
		else if(Event.m_EventId == NETEVENTTYPE_EXPLOSION)
		{
			m_Effects.Explosion(Event.m_Pos, OtherTeamAlpha(Event.m_VisualOwner));
		}
		else if(Event.m_EventId == NETEVENTTYPE_HAMMERHIT)
		{
			if(g_Config.m_DbgPredictEvents)
				dbg_msg("pred_event", "hammerhit-effect source=predict tick=%d pos=%.1f,%.1f", Event.m_Tick, Event.m_Pos.x, Event.m_Pos.y);
			m_Effects.HammerHit(Event.m_Pos, OtherTeamAlpha(Event.m_VisualOwner), 1.0f);
		}
		else if(Event.m_EventId == NETEVENTTYPE_DAMAGEIND)
		{
			m_Effects.DamageIndicator(Event.m_Pos, direction(Event.m_ExtraInfo / 256.0f), OtherTeamAlpha(Event.m_VisualOwner));
		}
		return true;
	});
}

void CGameClient::DetectStrongHook()
{
	CQmAxiomQuadTimeScope QuadTime(m_Collision, Client()->PrevGameTick(g_Config.m_ClDummy), Client()->GameTickSpeed());
	// attempt to detect strong/weak between players
	for(int FromPlayer = 0; FromPlayer < MAX_CLIENTS; FromPlayer++)
	{
		if(!m_Snap.m_aCharacters[FromPlayer].m_Active)
			continue;
		int ToPlayer = m_Snap.m_aCharacters[FromPlayer].m_Prev.m_HookedPlayer;
		if(ToPlayer < 0 || ToPlayer >= MAX_CLIENTS || !m_Snap.m_aCharacters[ToPlayer].m_Active || ToPlayer != m_Snap.m_aCharacters[FromPlayer].m_Cur.m_HookedPlayer)
			continue;
		if(absolute(minimum(m_aLastUpdateTick[ToPlayer], m_aLastUpdateTick[FromPlayer]) - Client()->GameTick(g_Config.m_ClDummy)) < Client()->GameTickSpeed() / 4)
			continue;
		if(m_Snap.m_aCharacters[FromPlayer].m_Prev.m_Direction != m_Snap.m_aCharacters[FromPlayer].m_Cur.m_Direction || m_Snap.m_aCharacters[ToPlayer].m_Prev.m_Direction != m_Snap.m_aCharacters[ToPlayer].m_Cur.m_Direction)
			continue;

		CCharacter *pFromCharWorld = m_GameWorld.GetCharacterById(FromPlayer);
		CCharacter *pToCharWorld = m_GameWorld.GetCharacterById(ToPlayer);
		if(!pFromCharWorld || !pToCharWorld)
			continue;

		m_aLastUpdateTick[ToPlayer] = m_aLastUpdateTick[FromPlayer] = Client()->GameTick(g_Config.m_ClDummy);

		float aPredictErr[2];
		CCharacterCore ToCharCur;
		ToCharCur.Read(&m_Snap.m_aCharacters[ToPlayer].m_Cur);

		CWorldCore World;

		for(int Direction = 0; Direction < 2; Direction++)
		{
			CCharacterCore ToChar = pFromCharWorld->GetCore();
			ToChar.Init(&World, Collision(), &m_Teams);
			World.m_apCharacters[ToPlayer] = &ToChar;
			ToChar.Read(&m_Snap.m_aCharacters[ToPlayer].m_Prev);

			CCharacterCore FromChar = pFromCharWorld->GetCore();
			FromChar.Init(&World, Collision(), &m_Teams);
			World.m_apCharacters[FromPlayer] = &FromChar;
			FromChar.Read(&m_Snap.m_aCharacters[FromPlayer].m_Prev);

			for(int Tick = Client()->PrevGameTick(g_Config.m_ClDummy); Tick < Client()->GameTick(g_Config.m_ClDummy); Tick++)
			{
				m_Collision.SetQmAxiomQuadTick(Tick + 1, Client()->GameTickSpeed());
				if(Direction == 0)
				{
					FromChar.Tick(false);
					ToChar.Tick(false);
				}
				else
				{
					ToChar.Tick(false);
					FromChar.Tick(false);
				}
				FromChar.Move();
				FromChar.Quantize();
				ToChar.Move();
				ToChar.Quantize();
			}
			aPredictErr[Direction] = distance(ToChar.m_Vel, ToCharCur.m_Vel);
		}
		const float LOW = 0.0001f;
		const float HIGH = 0.07f;
		if(aPredictErr[1] < LOW && aPredictErr[0] > HIGH)
		{
			if(m_CharOrder.HasStrongAgainst(ToPlayer, FromPlayer))
			{
				if(ToPlayer != m_Snap.m_LocalClientId)
					m_CharOrder.GiveWeak(ToPlayer);
				else
					m_CharOrder.GiveStrong(FromPlayer);
			}
		}
		else if(aPredictErr[0] < LOW && aPredictErr[1] > HIGH)
		{
			if(m_CharOrder.HasStrongAgainst(FromPlayer, ToPlayer))
			{
				if(ToPlayer != m_Snap.m_LocalClientId)
					m_CharOrder.GiveStrong(ToPlayer);
				else
					m_CharOrder.GiveWeak(FromPlayer);
			}
		}
	}
}

vec2 CGameClient::GetSmoothPos(int ClientId)
{
	SQmFastInputSettings Settings;
	Settings.m_Enabled = m_TClient.IsFastInputActive();
	Settings.m_FastAmountMs = g_Config.m_QmFastInputAmount;
	const float FastInputOffsetTicks = QmEffectiveFastInputOffsetTicks(Settings);
	const int FastInputTicks = QmFastInputPredictionTicks(FastInputOffsetTicks);
	const bool FastInputOthers = EffectiveFastInputOthers(this);
	const bool IsLocal = ClientId == m_Snap.m_LocalClientId || (PredictDummy() && ClientId == m_aLocalIds[!g_Config.m_ClDummy]);
	const int FastInputTicksClient = IsLocal || FastInputOthers ? FastInputTicks : 0;
	vec2 Pos = mix(m_aClients[ClientId].m_PrevPredicted.m_Pos, m_aClients[ClientId].m_Predicted.m_Pos, Client()->PredIntraGameTick(g_Config.m_ClDummy));
	int64_t Now = time_get();
	for(int i = 0; i < 2; i++)
	{
		int64_t Len = std::clamp(m_aClients[ClientId].m_aSmoothLen[i], (int64_t)1, time_freq());
		int64_t TimePassed = Now - m_aClients[ClientId].m_aSmoothStart[i];
		if(in_range(TimePassed, (int64_t)0, Len - 1))
		{
			float MixAmount = 1.f - std::pow(1.f - TimePassed / (float)Len, 1.2f);
			int SmoothTick;
			float SmoothIntra;
			Client()->GetSmoothTick(&SmoothTick, &SmoothIntra, MixAmount);

			if(ClientId != m_Snap.m_LocalClientId && FastInputOthers && FastInputTicksClient > 0)
				QmApplyFastInputOffset(FastInputOffsetTicks, SmoothTick, SmoothIntra);

			if(SmoothTick > 0 &&
				m_aClients[ClientId].m_aPredTick[(SmoothTick - 1) % 200] >= Client()->PrevGameTick(g_Config.m_ClDummy) &&
				m_aClients[ClientId].m_aPredTick[SmoothTick % 200] <= Client()->PredGameTick(g_Config.m_ClDummy) + FastInputTicksClient)
				Pos[i] = mix(m_aClients[ClientId].m_aPredPos[(SmoothTick - 1) % 200], m_aClients[ClientId].m_aPredPos[SmoothTick % 200], SmoothIntra)[i];
		}
	}
	return Pos;
}

int CGameClient::GetFastInputPredictionAmountMs()
{
	if(!m_TClient.IsFastInputActive())
		return 0;
	return std::max(0, g_Config.m_QmFastInputAmount);
}

int CGameClient::GetFastInputPredictionTicks()
{
	return FastInputPredictionTicks(EffectiveFastInputOffsetTicks(this));
}

int CGameClient::GetFastInputRenderAmountMs()
{
	return round_to_int(EffectiveFastInputOffsetTicks(this) * 20.0f);
}

vec2 CGameClient::GetFastInputPos(int ClientId)
{
	float PredIntraTick = Client()->PredIntraGameTick(g_Config.m_ClDummy);
	int PredTick = Client()->PredGameTick(g_Config.m_ClDummy);

	vec2 Pos = mix(m_aClients[ClientId].m_PrevPredicted.m_Pos, m_aClients[ClientId].m_Predicted.m_Pos, PredIntraTick);

	SQmFastInputSettings Settings;
	Settings.m_Enabled = m_TClient.IsFastInputActive();
	Settings.m_FastAmountMs = g_Config.m_QmFastInputAmount;
	const float FastInputOffsetTicks = QmEffectiveFastInputOffsetTicks(Settings);
	const int FastInputTicks = QmFastInputPredictionTicks(FastInputOffsetTicks);
	const bool FastInputOthers = EffectiveFastInputOthers(this);
	const int FastInputTicksClient = ClientId == m_Snap.m_LocalClientId || FastInputOthers ? FastInputTicks : 0;
	QmApplyFastInputOffset(FastInputOffsetTicks, PredTick, PredIntraTick);

	if(PredTick > 0 &&
		m_aClients[ClientId].m_aPredTick[(PredTick - 1) % 200] >= Client()->PrevGameTick(g_Config.m_ClDummy) &&
		m_aClients[ClientId].m_aPredTick[PredTick % 200] <= Client()->PredGameTick(g_Config.m_ClDummy) + FastInputTicksClient)
	{
		Pos = mix(m_aClients[ClientId].m_aPredPos[(PredTick - 1) % 200], m_aClients[ClientId].m_aPredPos[PredTick % 200], PredIntraTick);
	}

	return Pos;
}

vec2 CGameClient::GetFreezePos(int ClientId)
{
	vec2 Pos = mix(m_aClients[ClientId].m_PrevPredicted.m_Pos, m_aClients[ClientId].m_Predicted.m_Pos, Client()->PredIntraGameTick(g_Config.m_ClDummy));
	// int64_t Now = time_get();
	CCharacter *pChar = m_PredictedWorld.GetCharacterById(m_Snap.m_LocalClientId);
	CCharacter *pExtraChar = m_ExtraPredictedWorld.GetCharacterById(m_Snap.m_LocalClientId);

	// int64_t Len = clamp(m_aClients[ClientId].m_aSmoothLen[i], (int64_t)1, time_freq());
	// int64_t TimePassed = Now - m_aClients[ClientId].m_aSmoothStart[i];
	float MixAmount = 0.0f;
	int SmoothTick;
	float SmoothIntra;

	int AdjustTicks = 0;
	int DelayTicks = g_Config.m_QmUnfreezeLagDelayTicks;
	int64_t FreezeTime = 0;
	if(pExtraChar && pChar)
	{
		AdjustTicks = pChar->m_FreezeAccumulation;
		if(pExtraChar->m_AliveAccumulation > 0)
			AdjustTicks -= pExtraChar->m_AliveAccumulation;

		AdjustTicks = std::max(AdjustTicks, 0);
		FreezeTime = pChar->m_FreezeTime;

		AdjustTicks = static_cast<int>(std::min<int64_t>(FreezeTime, AdjustTicks));
	}
	if(g_Config.m_QmRemoveAnti && pChar && AdjustTicks > 0 && FreezeTime > 0)
		MixAmount = mix(0.0f, 1.0f, 1.0f - AdjustTicks / (float)DelayTicks);
	// else if(AdjustTicks == 0 && ClientId != m_Snap.m_LocalClientId)
	//	MixAmount = 1.f - std::pow(1.f - TimePassed / (float)Len, 1.2f);
	else // our tee when not frozen
		MixAmount = 1.f;

	Client()->GetSmoothFreezeTick(&SmoothTick, &SmoothIntra, MixAmount);

	m_SmoothTick = SmoothTick;
	m_SmoothIntraTick = SmoothIntra;

	SQmFastInputSettings Settings;
	Settings.m_Enabled = m_TClient.IsFastInputActive();
	Settings.m_FastAmountMs = g_Config.m_QmFastInputAmount;
	const float FastInputOffsetTicks = QmEffectiveFastInputOffsetTicks(Settings);
	const int FastInputTicks = QmFastInputPredictionTicks(FastInputOffsetTicks);
	const bool FastInputOthers = EffectiveFastInputOthers(this);
	const int FastInputTicksOthers = FastInputOthers ? FastInputTicks : 0;

	const bool IsLocal = ClientId == m_Snap.m_LocalClientId || (PredictDummy() && ClientId == m_aLocalIds[!g_Config.m_ClDummy]);
	if(IsLocal && m_TClient.IsFastInputActive())
	{
		QmApplyFastInputOffset(FastInputOffsetTicks, SmoothTick, SmoothIntra);
	}
	else if(!IsLocal && FastInputOthers)
	{
		QmApplyFastInputOffset(FastInputOffsetTicks, SmoothTick, SmoothIntra);
	}

	if(SmoothTick > 0 &&
		m_aClients[ClientId].m_aPredTick[(SmoothTick - 1) % 200] >= Client()->PrevGameTick(g_Config.m_ClDummy) &&
		m_aClients[ClientId].m_aPredTick[SmoothTick % 200] <= Client()->PredGameTick(g_Config.m_ClDummy) + (IsLocal ? FastInputTicks : FastInputTicksOthers))
	{
		Pos = mix(m_aClients[ClientId].m_aPredPos[(SmoothTick - 1) % 200], m_aClients[ClientId].m_aPredPos[SmoothTick % 200], SmoothIntra);
	}

	return Pos;
}

void CGameClient::Echo(const char *pString)
{
	m_Chat.Echo(pString);
}

void CGameClient::Echo(const char *pString, bool ForceVisible)
{
	m_Chat.Echo(pString, ForceVisible);
}

bool CGameClient::IsOtherTeam(int ClientId) const
{
	bool Local = m_Snap.m_LocalClientId == ClientId;

	// 快速练习的分支世界有自己的 solo 状态：练习里的 /solo /unsolo 只改预测
	// 世界，服务器快照的 solo 标志不会跟着变，直接用快照会把分身画成实体。
	auto SoloOf = [this](int Id) {
		bool Solo = Id >= 0 && Id < MAX_CLIENTS && m_aClients[Id].m_Solo;
		if(Id >= 0 && Id < MAX_CLIENTS)
			m_FastPractice.ResolvePracticeSoloState(Id, Solo);
		return Solo;
	};

	if(m_Snap.m_LocalClientId < 0)
	{
		return false;
	}
	else if((m_Snap.m_SpecInfo.m_Active && m_Snap.m_SpecInfo.m_SpectatorId == SPEC_FREEVIEW) || ClientId < 0)
	{
		return false;
	}
	else if(m_Snap.m_SpecInfo.m_Active && m_Snap.m_SpecInfo.m_SpectatorId != SPEC_FREEVIEW)
	{
		const int SpectatorId = m_Snap.m_SpecInfo.m_SpectatorId;
		// 跟随视角沿用被旁观者的 solo 语义：任一方处于 solo 即视为其他队伍
		//（冻结条、碰撞显示等据此隐藏/减淡）；自由视角由外层分支返回 false，仍能看到所有玩家。
		if(SpectatorId >= 0 && SpectatorId < MAX_CLIENTS && ClientId != SpectatorId &&
			(SoloOf(SpectatorId) || SoloOf(ClientId)))
			return true;
		if(m_Teams.Team(ClientId) == m_Teams.TeamSuper() || m_Teams.Team(SpectatorId) == m_Teams.TeamSuper())
			return false;
		return m_Teams.Team(ClientId) != m_Teams.Team(SpectatorId);
	}
	else if((SoloOf(m_Snap.m_LocalClientId) || SoloOf(ClientId)) && !Local)
	{
		return true;
	}

	if(m_Teams.Team(ClientId) == m_Teams.TeamSuper() || m_Teams.Team(m_Snap.m_LocalClientId) == m_Teams.TeamSuper())
		return false;

	return m_Teams.Team(ClientId) != m_Teams.Team(m_Snap.m_LocalClientId);
}

float CGameClient::OtherTeamAlpha(int ClientId) const
{
	return ClientId >= 0 && ClientId < MAX_CLIENTS && IsOtherTeam(ClientId) ? g_Config.m_ClShowOthersAlpha / 100.0f : 1.0f;
}

int CGameClient::SwitchStateTeam() const
{
	// 练习分支世界的开关状态按分支里的队伍取，与服务器快照的队伍无关。
	// 影子查看队伍只属于只读机关世界，不能覆盖主世界和练习分支的开关判定。
	const int PracticeTeam = m_FastPractice.PracticeSwitchTeam();
	if(PracticeTeam >= 0)
		return PracticeTeam;
	if(m_aSwitchStateTeam[g_Config.m_ClDummy] >= 0)
		return m_aSwitchStateTeam[g_Config.m_ClDummy];
	else if(m_Snap.m_LocalClientId < 0)
		return 0;
	else if(m_Snap.m_SpecInfo.m_Active && m_Snap.m_SpecInfo.m_SpectatorId != SPEC_FREEVIEW)
		return m_Teams.Team(m_Snap.m_SpecInfo.m_SpectatorId);
	return m_Teams.Team(m_Snap.m_LocalClientId);
}

bool CGameClient::IsLocalCharSuper() const
{
	if(m_Snap.m_LocalClientId < 0)
		return false;
	return m_aClients[m_Snap.m_LocalClientId].m_Super;
}

void CGameClient::ReloadNamedSingleFileAssetImage(int ImageId, const char *pCategoryId, const char *pActiveName)
{
	LoadNamedSingleFileImage(this, ImageId, pCategoryId, pActiveName);
	if(ImageId == IMAGE_ARROW || ImageId == IMAGE_STRONGWEAK)
		m_NamePlates.ResetNamePlates();
}

void CGameClient::LoadInitialGraphicsAssets(const std::function<void()> &OnAssetLoaded)
{
	// 按 g_pData 的图片表加载全部初始资源。启动与「图形资源重置后重建」共用这一条路径，
	// 保证两条路径不会各自漂移。
	for(int i = 0; i < g_pData->m_NumImages; i++)
	{
		if(i == IMAGE_GAME)
			LoadGameSkin(g_Config.m_ClAssetGame);
		else if(i == IMAGE_CURSOR)
			LoadNamedSingleFileImage(this, i, "gui_cursor", g_Config.m_ClAssetGuiCursor);
		else if(i == IMAGE_ARROW)
			LoadNamedSingleFileImage(this, i, "arrow", g_Config.m_ClAssetArrow);
		else if(i == IMAGE_EMOTICONS)
			LoadEmoticonsSkin(g_Config.m_ClAssetEmoticons);
		else if(i == IMAGE_PARTICLES)
			LoadParticlesSkin(g_Config.m_ClAssetParticles);
		else if(i == IMAGE_HUD)
			LoadHudSkin(g_Config.m_ClAssetHud);
		else if(i == IMAGE_EXTRAS)
			LoadExtrasSkin(g_Config.m_ClAssetExtras);
		else if(i == IMAGE_STRONGWEAK)
			LoadNamedSingleFileImage(this, i, "strong_weak", g_Config.m_ClAssetStrongWeak);
		else if(g_pData->m_aImages[i].m_pFilename[0] == '\0') // handle special null image without filename
			g_pData->m_aImages[i].m_Id = IGraphics::CTextureHandle();
		else
			g_pData->m_aImages[i].m_Id = Graphics()->LoadTexture(g_pData->m_aImages[i].m_pFilename, IStorage::TYPE_ALL);
		// 启动时逐项处理窗口事件、呈现进度；设备重建不传回调，避免重建途中重入渲染。
		if(OnAssetLoaded)
			OnAssetLoaded();
	}
}

void CGameClient::ReloadCustomAssetImagery()
{
	// 回退语义等在加载期读取开关，所以开关一变就要重载自定义素材图片本身；
	// 这里只排队：单帧解码全部图集会卡死渲染线程（表现为鼠标卡顿），
	// 实际重载由 ProcessPendingCustomAssetImageryReload 每帧分摊一个类别。
	// 正在按同一开关值重载时忽略重复触发；进行中开关又变了才从头重跑，保证各类别一致。
	if(m_PendingCustomAssetReloadStep >= 0 && m_PendingCustomAssetReloadFallback == g_Config.m_QmBlankAssetFallback)
		return;
	m_PendingCustomAssetReloadStep = 0;
	m_PendingCustomAssetReloadFallback = g_Config.m_QmBlankAssetFallback;
}

void CGameClient::ProcessPendingCustomAssetImageryReload()
{
	if(m_PendingCustomAssetReloadStep < 0)
		return;

	// default 选择与开关无关，跳过重载避免无谓的整包解码与 GPU 上传（blank 除外）。
	switch(m_PendingCustomAssetReloadStep)
	{
	case 0:
		if(str_comp(g_Config.m_ClAssetGame, "default") != 0)
			LoadGameSkin(g_Config.m_ClAssetGame);
		break;
	case 1:
		if(str_comp(g_Config.m_ClAssetEmoticons, "default") != 0)
			LoadEmoticonsSkin(g_Config.m_ClAssetEmoticons);
		break;
	case 2:
		if(str_comp(g_Config.m_ClAssetParticles, "default") != 0)
			LoadParticlesSkin(g_Config.m_ClAssetParticles);
		break;
	case 3:
		if(str_comp(g_Config.m_ClAssetHud, "default") != 0)
			LoadHudSkin(g_Config.m_ClAssetHud);
		break;
	case 4:
		if(str_comp(g_Config.m_ClAssetExtras, "default") != 0)
			LoadExtrasSkin(g_Config.m_ClAssetExtras);
		break;
	case 5:
		if(str_comp(g_Config.m_ClAssetGuiCursor, "default") != 0)
			ReloadNamedSingleFileAssetImage(IMAGE_CURSOR, "gui_cursor", g_Config.m_ClAssetGuiCursor);
		break;
	case 6:
		if(str_comp(g_Config.m_ClAssetArrow, "default") != 0)
			ReloadNamedSingleFileAssetImage(IMAGE_ARROW, "arrow", g_Config.m_ClAssetArrow);
		break;
	case 7:
		if(str_comp(g_Config.m_ClAssetStrongWeak, "default") != 0)
			ReloadNamedSingleFileAssetImage(IMAGE_STRONGWEAK, "strong_weak", g_Config.m_ClAssetStrongWeak);
		break;
	case 8:
		if(IsBlankAssetName(g_Config.m_ClAssetsEntities))
			m_MapImages.ChangeEntitiesPath(g_Config.m_ClAssetsEntities);
		break;
	}
	m_PendingCustomAssetReloadStep = m_PendingCustomAssetReloadStep >= 8 ? -1 : m_PendingCustomAssetReloadStep + 1;
}

void CGameClient::OnGraphicsResourcesReset()
{
	// 设备重建后所有 GPU 资源都已随设备消失。引擎侧的句柄已经通过纪元自增全部失效，
	// 这里负责把游戏侧的资源重新建起来。
	log_info("gfx", "graphics resources were reset, reloading game assets (generation %u)", Graphics()->GraphicsResourcesResetVersion());

	// 资产重载也可能触发文字绘制或容器清理，先撤销文字侧的旧 GPU 资源引用。
	if(!TextRender()->OnGraphicsResourcesReset())
		log_warn("gfx", "Text texture recovery is pending; retrying from the main loop.");
	m_QmIconPrewarm.Invalidate();

	// 先让所有旧句柄显式作废，避免任何一次误用旧句柄的绘制落到新设备上。
	for(int i = 0; i < g_pData->m_NumImages; i++)
		g_pData->m_aImages[i].m_Id.Invalidate();

	// 标记为未加载，让各个 Load*Skin 走完整的加载分支（而不是因为“已加载”直接返回）。
	m_GameSkinLoaded = false;
	m_EmoticonsSkinLoaded = false;
	m_ParticlesSkinLoaded = false;
	m_HudSkinLoaded = false;
	m_ExtrasSkinLoaded = false;

	LoadInitialGraphicsAssets();

	log_info("gfx", "game assets reloaded after graphics resources reset");
	m_NamePlates.OnGraphicsResourcesReset();
}

CGameClient::CImageAsset CGameClient::LoadAssetFromPath(const char *pPath, bool AsDir, int AssetId, const char *pDirectory) const
{
	CImageAsset LoadedAsset;
	LoadedAsset.m_IsBlank = IsBlankAssetName(pPath);
	LoadedAsset.m_IsDefault = str_comp(pPath, "default") == 0 || LoadedAsset.m_IsBlank;
	if(LoadedAsset.m_IsDefault)
	{
		str_copy(LoadedAsset.m_aPath, g_pData->m_aImages[AssetId].m_pFilename);
	}
	else if(AsDir)
	{
		str_format(LoadedAsset.m_aPath, sizeof(LoadedAsset.m_aPath), "assets/%s/%s/%s", pDirectory, pPath, g_pData->m_aImages[AssetId].m_pFilename);
	}
	else
	{
		str_format(LoadedAsset.m_aPath, sizeof(LoadedAsset.m_aPath), "assets/%s/%s.png", pDirectory, pPath);
	}

	Graphics()->LoadPng(LoadedAsset.m_ImageInfo, LoadedAsset.m_aPath, IStorage::TYPE_ALL);
	return LoadedAsset;
}

void CGameClient::LoadGameSkin(const char *pPath, bool AsDir)
{
	CImageAsset LoadedAsset = LoadAssetFromPath(pPath, AsDir, IMAGE_GAME, "game");
	CImageInfo &ImgInfo = LoadedAsset.m_ImageInfo;
	const bool PngLoaded = LoadedAsset.IsLoaded();
	const bool IsDefault = LoadedAsset.m_IsDefault;
	const bool IsBlankAsset = LoadedAsset.m_IsBlank;
	// 开关打开时 blank 直接按默认图加载（不清空、不再另解码一份回退源），结果等价且省一半解码。
	if(IsBlankAsset && PngLoaded && g_Config.m_QmBlankAssetFallback == 0)
		ClearImageToTransparent(ImgInfo);

	const bool ImageValid = PngLoaded &&
				Graphics()->CheckImageDivisibility(LoadedAsset.m_aPath, ImgInfo, g_pData->m_aSprites[SPRITE_HEALTH_FULL].m_pSet->m_Gridx, g_pData->m_aSprites[SPRITE_HEALTH_FULL].m_pSet->m_Gridy, true) &&
				Graphics()->IsImageFormatRgba(LoadedAsset.m_aPath, ImgInfo);
	if(!ImageValid && !IsDefault)
	{
		ImgInfo.Free();
		if(PngLoaded || AsDir)
			LoadGameSkin("default");
		else
			LoadGameSkin(pPath, true);
		return;
	}

	if(ImageValid && m_GameSkinLoaded)
	{
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteHealthFull);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteHealthEmpty);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteArmorFull);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteArmorEmpty);

		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponHammerCursor);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGunCursor);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponShotgunCursor);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGrenadeCursor);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponNinjaCursor);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponLaserCursor);

		for(auto &SpriteWeaponCursor : m_GameSkin.m_aSpriteWeaponCursors)
		{
			SpriteWeaponCursor = IGraphics::CTextureHandle();
		}

		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteHookChain);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteHookHead);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponHammer);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGun);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponShotgun);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGrenade);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponNinja);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponLaser);

		for(auto &SpriteWeapon : m_GameSkin.m_aSpriteWeapons)
		{
			SpriteWeapon = IGraphics::CTextureHandle();
		}

		for(auto &SpriteParticle : m_GameSkin.m_aSpriteParticles)
		{
			Graphics()->UnloadTexture(&SpriteParticle);
		}

		for(auto &SpriteStar : m_GameSkin.m_aSpriteStars)
		{
			Graphics()->UnloadTexture(&SpriteStar);
		}

		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGunProjectile);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponShotgunProjectile);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGrenadeProjectile);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponHammerProjectile);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponNinjaProjectile);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponLaserProjectile);

		for(auto &SpriteWeaponProjectile : m_GameSkin.m_aSpriteWeaponProjectiles)
		{
			SpriteWeaponProjectile = IGraphics::CTextureHandle();
		}

		for(int i = 0; i < 3; ++i)
		{
			Graphics()->UnloadTexture(&m_GameSkin.m_aSpriteWeaponGunMuzzles[i]);
			Graphics()->UnloadTexture(&m_GameSkin.m_aSpriteWeaponShotgunMuzzles[i]);
			Graphics()->UnloadTexture(&m_GameSkin.m_aaSpriteWeaponNinjaMuzzles[i]);

			for(auto &SpriteWeaponsMuzzle : m_GameSkin.m_aaSpriteWeaponsMuzzles)
			{
				SpriteWeaponsMuzzle[i] = IGraphics::CTextureHandle();
			}
		}

		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupHealth);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupFreeze);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupArmor);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupArmorShotgun);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupArmorGrenade);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupArmorLaser);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupArmorNinja);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupGrenade);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupShotgun);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupLaser);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupNinja);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupGun);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupHammer);

		for(auto &SpritePickupWeapon : m_GameSkin.m_aSpritePickupWeapons)
		{
			SpritePickupWeapon = IGraphics::CTextureHandle();
		}

		for(auto &SpritePickupWeaponArmor : m_GameSkin.m_aSpritePickupWeaponArmor)
		{
			SpritePickupWeaponArmor = IGraphics::CTextureHandle();
		}

		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteFlagBlue);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteFlagRed);

		if(m_GameSkin.IsSixup())
		{
			Graphics()->UnloadTexture(&m_GameSkin.m_SpriteNinjaBarFullLeft);
			Graphics()->UnloadTexture(&m_GameSkin.m_SpriteNinjaBarFull);
			Graphics()->UnloadTexture(&m_GameSkin.m_SpriteNinjaBarEmpty);
			Graphics()->UnloadTexture(&m_GameSkin.m_SpriteNinjaBarEmptyRight);
		}

		m_GameSkinLoaded = false;
	}

	// 为不可见资源准备默认图回退
	std::optional<CImageInfo> FallbackImgInfo;
	// 只有开关打开时才需要回退来源；关闭时（默认）不解码这张默认图集，省下它的内存与解码时间。
	if(g_Config.m_QmBlankAssetFallback != 0 && ImageValid && !IsDefault)
	{
		CImageInfo ImgDefaultInfo;
		if(Graphics()->LoadPng(ImgDefaultInfo, g_pData->m_aImages[IMAGE_GAME].m_pFilename, IStorage::TYPE_ALL))
			FallbackImgInfo = std::move(ImgDefaultInfo);
	}

	if(ImageValid)
	{
		m_GameSkin.m_SpriteHealthFull = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HEALTH_FULL]);
		m_GameSkin.m_SpriteHealthEmpty = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HEALTH_EMPTY]);
		m_GameSkin.m_SpriteArmorFull = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_ARMOR_FULL]);
		m_GameSkin.m_SpriteArmorEmpty = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_ARMOR_EMPTY]);

		m_GameSkin.m_SpriteWeaponHammerCursor = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_HAMMER_CURSOR]);
		m_GameSkin.m_SpriteWeaponGunCursor = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GUN_CURSOR]);
		m_GameSkin.m_SpriteWeaponShotgunCursor = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_SHOTGUN_CURSOR]);
		m_GameSkin.m_SpriteWeaponGrenadeCursor = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GRENADE_CURSOR]);
		m_GameSkin.m_SpriteWeaponNinjaCursor = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_NINJA_CURSOR]);
		m_GameSkin.m_SpriteWeaponLaserCursor = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_LASER_CURSOR]);

		m_GameSkin.m_aSpriteWeaponCursors[0] = m_GameSkin.m_SpriteWeaponHammerCursor;
		m_GameSkin.m_aSpriteWeaponCursors[1] = m_GameSkin.m_SpriteWeaponGunCursor;
		m_GameSkin.m_aSpriteWeaponCursors[2] = m_GameSkin.m_SpriteWeaponShotgunCursor;
		m_GameSkin.m_aSpriteWeaponCursors[3] = m_GameSkin.m_SpriteWeaponGrenadeCursor;
		m_GameSkin.m_aSpriteWeaponCursors[4] = m_GameSkin.m_SpriteWeaponLaserCursor;
		m_GameSkin.m_aSpriteWeaponCursors[5] = m_GameSkin.m_SpriteWeaponNinjaCursor;

		// weapons and hook
		m_GameSkin.m_SpriteHookChain = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HOOK_CHAIN]);
		m_GameSkin.m_SpriteHookHead = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HOOK_HEAD]);
		m_GameSkin.m_SpriteWeaponHammer = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_HAMMER_BODY]);
		m_GameSkin.m_SpriteWeaponGun = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GUN_BODY]);
		m_GameSkin.m_SpriteWeaponShotgun = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_SHOTGUN_BODY]);
		m_GameSkin.m_SpriteWeaponGrenade = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GRENADE_BODY]);
		m_GameSkin.m_SpriteWeaponNinja = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_NINJA_BODY]);
		m_GameSkin.m_SpriteWeaponLaser = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_LASER_BODY]);

		m_GameSkin.m_aSpriteWeapons[0] = m_GameSkin.m_SpriteWeaponHammer;
		m_GameSkin.m_aSpriteWeapons[1] = m_GameSkin.m_SpriteWeaponGun;
		m_GameSkin.m_aSpriteWeapons[2] = m_GameSkin.m_SpriteWeaponShotgun;
		m_GameSkin.m_aSpriteWeapons[3] = m_GameSkin.m_SpriteWeaponGrenade;
		m_GameSkin.m_aSpriteWeapons[4] = m_GameSkin.m_SpriteWeaponLaser;
		m_GameSkin.m_aSpriteWeapons[5] = m_GameSkin.m_SpriteWeaponNinja;

		// particles
		for(int i = 0; i < 9; ++i)
		{
			m_GameSkin.m_aSpriteParticles[i] = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART1 + i]);
		}

		// stars
		for(int i = 0; i < 3; ++i)
		{
			m_GameSkin.m_aSpriteStars[i] = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_STAR1 + i]);
		}

		// projectiles
		m_GameSkin.m_SpriteWeaponGunProjectile = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GUN_PROJ]);
		m_GameSkin.m_SpriteWeaponShotgunProjectile = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_SHOTGUN_PROJ]);
		m_GameSkin.m_SpriteWeaponGrenadeProjectile = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GRENADE_PROJ]);

		// these weapons have no projectiles
		m_GameSkin.m_SpriteWeaponHammerProjectile = IGraphics::CTextureHandle();
		m_GameSkin.m_SpriteWeaponNinjaProjectile = IGraphics::CTextureHandle();

		m_GameSkin.m_SpriteWeaponLaserProjectile = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_LASER_PROJ]);

		m_GameSkin.m_aSpriteWeaponProjectiles[0] = m_GameSkin.m_SpriteWeaponHammerProjectile;
		m_GameSkin.m_aSpriteWeaponProjectiles[1] = m_GameSkin.m_SpriteWeaponGunProjectile;
		m_GameSkin.m_aSpriteWeaponProjectiles[2] = m_GameSkin.m_SpriteWeaponShotgunProjectile;
		m_GameSkin.m_aSpriteWeaponProjectiles[3] = m_GameSkin.m_SpriteWeaponGrenadeProjectile;
		m_GameSkin.m_aSpriteWeaponProjectiles[4] = m_GameSkin.m_SpriteWeaponLaserProjectile;
		m_GameSkin.m_aSpriteWeaponProjectiles[5] = m_GameSkin.m_SpriteWeaponNinjaProjectile;

		// muzzles
		for(int i = 0; i < 3; ++i)
		{
			m_GameSkin.m_aSpriteWeaponGunMuzzles[i] = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GUN_MUZZLE1 + i]);
			m_GameSkin.m_aSpriteWeaponShotgunMuzzles[i] = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_SHOTGUN_MUZZLE1 + i]);
			m_GameSkin.m_aaSpriteWeaponNinjaMuzzles[i] = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_NINJA_MUZZLE1 + i]);

			m_GameSkin.m_aaSpriteWeaponsMuzzles[1][i] = m_GameSkin.m_aSpriteWeaponGunMuzzles[i];
			m_GameSkin.m_aaSpriteWeaponsMuzzles[2][i] = m_GameSkin.m_aSpriteWeaponShotgunMuzzles[i];
			m_GameSkin.m_aaSpriteWeaponsMuzzles[5][i] = m_GameSkin.m_aaSpriteWeaponNinjaMuzzles[i];
		}

		// pickups
		m_GameSkin.m_SpritePickupHealth = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_HEALTH]);
		m_GameSkin.m_SpritePickupFreeze = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_FREEZE]);
		m_GameSkin.m_SpritePickupArmor = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_ARMOR]);
		m_GameSkin.m_SpritePickupHammer = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_HAMMER]);
		m_GameSkin.m_SpritePickupGun = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_GUN]);
		m_GameSkin.m_SpritePickupShotgun = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_SHOTGUN]);
		m_GameSkin.m_SpritePickupGrenade = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_GRENADE]);
		m_GameSkin.m_SpritePickupLaser = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_LASER]);
		m_GameSkin.m_SpritePickupNinja = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_NINJA]);
		m_GameSkin.m_SpritePickupArmorShotgun = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_ARMOR_SHOTGUN]);
		m_GameSkin.m_SpritePickupArmorGrenade = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_ARMOR_GRENADE]);
		m_GameSkin.m_SpritePickupArmorNinja = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_ARMOR_NINJA]);
		m_GameSkin.m_SpritePickupArmorLaser = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_ARMOR_LASER]);

		m_GameSkin.m_aSpritePickupWeapons[0] = m_GameSkin.m_SpritePickupHammer;
		m_GameSkin.m_aSpritePickupWeapons[1] = m_GameSkin.m_SpritePickupGun;
		m_GameSkin.m_aSpritePickupWeapons[2] = m_GameSkin.m_SpritePickupShotgun;
		m_GameSkin.m_aSpritePickupWeapons[3] = m_GameSkin.m_SpritePickupGrenade;
		m_GameSkin.m_aSpritePickupWeapons[4] = m_GameSkin.m_SpritePickupLaser;
		m_GameSkin.m_aSpritePickupWeapons[5] = m_GameSkin.m_SpritePickupNinja;

		m_GameSkin.m_aSpritePickupWeaponArmor[0] = m_GameSkin.m_SpritePickupArmorShotgun;
		m_GameSkin.m_aSpritePickupWeaponArmor[1] = m_GameSkin.m_SpritePickupArmorGrenade;
		m_GameSkin.m_aSpritePickupWeaponArmor[2] = m_GameSkin.m_SpritePickupArmorNinja;
		m_GameSkin.m_aSpritePickupWeaponArmor[3] = m_GameSkin.m_SpritePickupArmorLaser;

		// flags
		m_GameSkin.m_SpriteFlagBlue = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_FLAG_BLUE]);
		m_GameSkin.m_SpriteFlagRed = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_FLAG_RED]);

		// ninja bar (0.7)
		if(!Graphics()->IsSpriteTextureFullyTransparent(ImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_FULL_LEFT]) ||
			!Graphics()->IsSpriteTextureFullyTransparent(ImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_FULL]) ||
			!Graphics()->IsSpriteTextureFullyTransparent(ImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_EMPTY]) ||
			!Graphics()->IsSpriteTextureFullyTransparent(ImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_EMPTY_RIGHT]))
		{
			m_GameSkin.m_SpriteNinjaBarFullLeft = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_FULL_LEFT]);
			m_GameSkin.m_SpriteNinjaBarFull = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_FULL]);
			m_GameSkin.m_SpriteNinjaBarEmpty = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_EMPTY]);
			m_GameSkin.m_SpriteNinjaBarEmptyRight = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_EMPTY_RIGHT]);
		}

		m_GameSkinLoaded = true;
	}
	ImgInfo.Free();
	if(FallbackImgInfo.has_value())
		FallbackImgInfo.value().Free();
}

void CGameClient::LoadEmoticonsSkin(const char *pPath, bool AsDir)
{
	CImageAsset LoadedAsset = LoadAssetFromPath(pPath, AsDir, IMAGE_EMOTICONS, "emoticons");
	CImageInfo &ImgInfo = LoadedAsset.m_ImageInfo;
	const bool PngLoaded = LoadedAsset.IsLoaded();
	const bool IsDefault = LoadedAsset.m_IsDefault;
	const bool IsBlankAsset = LoadedAsset.m_IsBlank;
	// 开关打开时 blank 直接按默认图加载（不清空、不再另解码一份回退源），结果等价且省一半解码。
	if(IsBlankAsset && PngLoaded && g_Config.m_QmBlankAssetFallback == 0)
		ClearImageToTransparent(ImgInfo);

	const bool ImageValid = PngLoaded &&
				Graphics()->CheckImageDivisibility(LoadedAsset.m_aPath, ImgInfo, g_pData->m_aSprites[SPRITE_OOP].m_pSet->m_Gridx, g_pData->m_aSprites[SPRITE_OOP].m_pSet->m_Gridy, true) &&
				Graphics()->IsImageFormatRgba(LoadedAsset.m_aPath, ImgInfo);
	if(!ImageValid && !IsDefault)
	{
		ImgInfo.Free();
		if(PngLoaded || AsDir)
			LoadEmoticonsSkin("default");
		else
			LoadEmoticonsSkin(pPath, true);
		return;
	}

	if(ImageValid && m_EmoticonsSkinLoaded)
	{
		for(auto &SpriteEmoticon : m_EmoticonsSkin.m_aSpriteEmoticons)
			Graphics()->UnloadTexture(&SpriteEmoticon);

		m_EmoticonsSkinLoaded = false;
	}

	// 为不可见资源准备默认图回退。回退图必须是**同一图集**的默认文件：
	// sprite 的格坐标按各自 set 的网格换算，换成别的图集（列数不同）会取到完全不相干的区域。
	std::optional<CImageInfo> FallbackImgInfo;
	// 只有开关打开时才需要回退来源；关闭时（默认）不解码这张默认图集，省下它的内存与解码时间。
	if(g_Config.m_QmBlankAssetFallback != 0 && ImageValid && !IsDefault)
	{
		CImageInfo ImgDefaultInfo;
		if(Graphics()->LoadPng(ImgDefaultInfo, g_pData->m_aImages[IMAGE_EMOTICONS].m_pFilename, IStorage::TYPE_ALL))
			FallbackImgInfo = std::move(ImgDefaultInfo);
	}

	if(ImageValid)
	{
		// 表情属装饰性资源：默认（qm_blank_asset_fallback 关闭）时皮肤作者有意留空的格子保持空白；
		// 打开开关才按官方行为用同图集默认图的同位置贴图补齐。回退成功的那条日志由引擎打印。
		for(int i = 0; i < 16; ++i)
		{
			const auto *pSprite = &g_pData->m_aSprites[SPRITE_OOP + i];
			// 空白材质整张留空是用户显式选择的结果，不必逐格告警。
			if(!IsBlankAsset && Graphics()->IsSpriteTextureFullyTransparent(ImgInfo, pSprite) &&
				(g_Config.m_QmBlankAssetFallback == 0 || !FallbackImgInfo.has_value()))
				log_warn("graphics", "Emoticon asset '%s' is empty and stays blank", pSprite->m_pName);
			m_EmoticonsSkin.m_aSpriteEmoticons[i] = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, pSprite);
			m_Emoticon.SetCollisionMask(i, ImgInfo, *pSprite, FallbackImgInfo.has_value() ? &FallbackImgInfo.value() : nullptr);
		}

		m_EmoticonsSkinLoaded = true;
	}
	ImgInfo.Free();
	if(FallbackImgInfo.has_value())
		FallbackImgInfo.value().Free();
}

void CGameClient::LoadParticlesSkin(const char *pPath, bool AsDir)
{
	CImageAsset LoadedAsset = LoadAssetFromPath(pPath, AsDir, IMAGE_PARTICLES, "particles");
	CImageInfo &ImgInfo = LoadedAsset.m_ImageInfo;
	const bool PngLoaded = LoadedAsset.IsLoaded();
	const bool IsDefault = LoadedAsset.m_IsDefault;
	const bool IsBlankAsset = LoadedAsset.m_IsBlank;
	// 开关打开时 blank 直接按默认图加载（不清空、不再另解码一份回退源），结果等价且省一半解码。
	if(IsBlankAsset && PngLoaded && g_Config.m_QmBlankAssetFallback == 0)
		ClearImageToTransparent(ImgInfo);

	// 为不可见资源准备默认图回退。回退图必须是**同一图集**的默认文件：
	// sprite 的格坐标按各自 set 的网格换算，换成别的图集（列数不同）会取到完全不相干的区域。
	std::optional<CImageInfo> FallbackImgInfo;
	// 只有开关打开时才需要回退来源；关闭时（默认）不解码这张默认图集，省下它的内存与解码时间。
	if(g_Config.m_QmBlankAssetFallback != 0 && PngLoaded && !IsDefault)
	{
		CImageInfo ImgDefaultInfo;
		if(Graphics()->LoadPng(ImgDefaultInfo, g_pData->m_aImages[IMAGE_PARTICLES].m_pFilename, IStorage::TYPE_ALL))
			FallbackImgInfo = std::move(ImgDefaultInfo);
	}
	const bool ValidImage = PngLoaded && Graphics()->CheckImageDivisibility(LoadedAsset.m_aPath, ImgInfo, g_pData->m_aSprites[SPRITE_PART_SLICE].m_pSet->m_Gridx, g_pData->m_aSprites[SPRITE_PART_SLICE].m_pSet->m_Gridy, true) && Graphics()->IsImageFormatRgba(LoadedAsset.m_aPath, ImgInfo);
	if(!ValidImage && !IsDefault)
	{
		ImgInfo.Free();
		if(AsDir)
			LoadParticlesSkin("default");
		else
			LoadParticlesSkin(pPath, true);
	}
	else if(ValidImage)
	{
		auto UnloadParticleSkin = [this](SClientParticlesSkin &Skin) {
			Graphics()->UnloadTexture(&Skin.m_SpriteParticleSlice);
			Graphics()->UnloadTexture(&Skin.m_SpriteParticleBall);
			for(auto &Texture : Skin.m_aSpriteParticleSplat)
				Graphics()->UnloadTexture(&Texture);
			Graphics()->UnloadTexture(&Skin.m_SpriteParticleSmoke);
			Graphics()->UnloadTexture(&Skin.m_SpriteParticleShell);
			Graphics()->UnloadTexture(&Skin.m_SpriteParticleExpl);
			Graphics()->UnloadTexture(&Skin.m_SpriteParticleAirJump);
			Graphics()->UnloadTexture(&Skin.m_SpriteParticleHit);
		};
		SClientParticlesSkin Candidate;
		Candidate.m_SpriteParticleSlice = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_SLICE]);
		Candidate.m_SpriteParticleBall = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_BALL]);
		for(int i = 0; i < 3; ++i)
			Candidate.m_aSpriteParticleSplat[i] = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_SPLAT01 + i]);
		Candidate.m_SpriteParticleSmoke = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_SMOKE]);
		Candidate.m_SpriteParticleShell = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_SHELL]);
		Candidate.m_SpriteParticleExpl = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_EXPL01]);
		Candidate.m_SpriteParticleAirJump = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_AIRJUMP]);
		Candidate.m_SpriteParticleHit = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_HIT01]);

		Candidate.m_aSpriteParticles[0] = Candidate.m_SpriteParticleSlice;
		Candidate.m_aSpriteParticles[1] = Candidate.m_SpriteParticleBall;
		for(int i = 0; i < 3; ++i)
			Candidate.m_aSpriteParticles[2 + i] = Candidate.m_aSpriteParticleSplat[i];
		Candidate.m_aSpriteParticles[5] = Candidate.m_SpriteParticleSmoke;
		Candidate.m_aSpriteParticles[6] = Candidate.m_SpriteParticleShell;
		Candidate.m_aSpriteParticles[7] = Candidate.m_SpriteParticleExpl;
		Candidate.m_aSpriteParticles[8] = Candidate.m_SpriteParticleAirJump;
		Candidate.m_aSpriteParticles[9] = Candidate.m_SpriteParticleHit;

		bool CandidateValid = true;
		for(const auto &Texture : Candidate.m_aSpriteParticles)
			CandidateValid &= Texture.IsValid();
		if(CandidateValid)
		{
			if(m_ParticlesSkinLoaded)
				UnloadParticleSkin(m_ParticlesSkin);
			m_ParticlesSkin = Candidate;
			m_ParticlesSkinLoaded = true;
		}
		else
		{
			UnloadParticleSkin(Candidate);
			if(!IsDefault)
				LoadParticlesSkin("default");
		}
	}
	ImgInfo.Free();
	if(FallbackImgInfo.has_value())
		FallbackImgInfo.value().Free();
}

void CGameClient::LoadHudSkin(const char *pPath, bool AsDir)
{
	CImageAsset LoadedAsset = LoadAssetFromPath(pPath, AsDir, IMAGE_HUD, "hud");
	CImageInfo &ImgInfo = LoadedAsset.m_ImageInfo;
	const bool PngLoaded = LoadedAsset.IsLoaded();
	const bool IsDefault = LoadedAsset.m_IsDefault;
	const bool IsBlankAsset = LoadedAsset.m_IsBlank;
	// 开关打开时 blank 直接按默认图加载（不清空、不再另解码一份回退源），结果等价且省一半解码。
	if(IsBlankAsset && PngLoaded && g_Config.m_QmBlankAssetFallback == 0)
		ClearImageToTransparent(ImgInfo);

	const bool ImageValid = PngLoaded &&
				Graphics()->CheckImageDivisibility(LoadedAsset.m_aPath, ImgInfo, g_pData->m_aSprites[SPRITE_HUD_AIRJUMP].m_pSet->m_Gridx, g_pData->m_aSprites[SPRITE_HUD_AIRJUMP].m_pSet->m_Gridy, true) &&
				Graphics()->IsImageFormatRgba(LoadedAsset.m_aPath, ImgInfo);
	if(!ImageValid && !IsDefault)
	{
		ImgInfo.Free();
		if(PngLoaded || AsDir)
			LoadHudSkin("default");
		else
			LoadHudSkin(pPath, true);
		return;
	}

	if(ImageValid && m_HudSkinLoaded)
	{
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudAirjump);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudAirjumpEmpty);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudSolo);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudCollisionDisabled);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudEndlessJump);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudEndlessHook);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudJetpack);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudFreezeBarFullLeft);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudFreezeBarFull);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudFreezeBarEmpty);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudFreezeBarEmptyRight);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudNinjaBarFullLeft);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudNinjaBarFull);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudNinjaBarEmpty);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudNinjaBarEmptyRight);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudHookHitDisabled);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudHammerHitDisabled);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudShotgunHitDisabled);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudGrenadeHitDisabled);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudLaserHitDisabled);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudGunHitDisabled);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudDeepFrozen);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudLiveFrozen);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudTeleportGrenade);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudTeleportGun);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudTeleportLaser);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudPracticeMode);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudLockMode);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudTeam0Mode);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudDummyHammer);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudDummyCopy);
		m_HudSkinLoaded = false;
	}

	// 为不可见资源准备默认图回退。回退图必须是**同一图集**的默认文件：
	// sprite 的格坐标按各自 set 的网格换算，换成别的图集（列数不同）会取到完全不相干的区域。
	std::optional<CImageInfo> FallbackImgInfo;
	// 只有开关打开时才需要回退来源；关闭时（默认）不解码这张默认图集，省下它的内存与解码时间。
	if(g_Config.m_QmBlankAssetFallback != 0 && ImageValid && !IsDefault)
	{
		CImageInfo ImgDefaultInfo;
		if(Graphics()->LoadPng(ImgDefaultInfo, g_pData->m_aImages[IMAGE_HUD].m_pFilename, IStorage::TYPE_ALL))
			FallbackImgInfo = std::move(ImgDefaultInfo);
	}

	if(ImageValid)
	{
		// HUD 图标是装饰性状态提示，且 set_hud 一直在新增 sprite（lock / team0 / practice /
		// dummy 等都是后加的），旧皮肤这些格子空白属常态，不是资源损坏。皮肤是"完整替换"
		// 语义：回退默认图会让作者有意留空（想隐藏某图标）的格子又冒出来，还会混入默认皮肤
		// 的风格。因此这里有意偏离上游（上游会把全透明区域换成同图集默认图）——保持空白，
		// 只在日志中提示，便于排查真正损坏的资源。
		// 是否回退由 qm_blank_asset_fallback 决定：默认关闭时保持上面的「留空即隐藏某图标」语义，
		// 打开时按官方行为用同图集默认图同位置的贴图补齐空白格（回退成功的日志由引擎打印）。
		for(int SpriteId = SPRITE_HUD_AIRJUMP; SpriteId <= SPRITE_HUD_TEAM0_MODE; SpriteId++)
		{
			const auto *pSprite = &g_pData->m_aSprites[SpriteId];
			// 空白材质整张留空是用户显式选择的结果，不必逐格告警。
			if(!IsBlankAsset && Graphics()->IsSpriteTextureFullyTransparent(ImgInfo, pSprite) &&
				(g_Config.m_QmBlankAssetFallback == 0 || !FallbackImgInfo.has_value()))
				log_warn("graphics", "HUD asset '%s' is empty and stays blank", pSprite->m_pName);
		}

		m_HudSkin.m_SpriteHudAirjump = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_AIRJUMP]);
		m_HudSkin.m_SpriteHudAirjumpEmpty = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_AIRJUMP_EMPTY]);
		m_HudSkin.m_SpriteHudSolo = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_SOLO]);
		m_HudSkin.m_SpriteHudCollisionDisabled = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_COLLISION_DISABLED]);
		m_HudSkin.m_SpriteHudEndlessJump = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_ENDLESS_JUMP]);
		m_HudSkin.m_SpriteHudEndlessHook = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_ENDLESS_HOOK]);
		m_HudSkin.m_SpriteHudJetpack = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_JETPACK]);
		m_HudSkin.m_SpriteHudFreezeBarFullLeft = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_FREEZE_BAR_FULL_LEFT]);
		m_HudSkin.m_SpriteHudFreezeBarFull = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_FREEZE_BAR_FULL]);
		m_HudSkin.m_SpriteHudFreezeBarEmpty = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_FREEZE_BAR_EMPTY]);
		m_HudSkin.m_SpriteHudFreezeBarEmptyRight = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_FREEZE_BAR_EMPTY_RIGHT]);
		m_HudSkin.m_SpriteHudNinjaBarFullLeft = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_NINJA_BAR_FULL_LEFT]);
		m_HudSkin.m_SpriteHudNinjaBarFull = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_NINJA_BAR_FULL]);
		m_HudSkin.m_SpriteHudNinjaBarEmpty = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_NINJA_BAR_EMPTY]);
		m_HudSkin.m_SpriteHudNinjaBarEmptyRight = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_NINJA_BAR_EMPTY_RIGHT]);
		m_HudSkin.m_SpriteHudHookHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_HOOK_HIT_DISABLED]);
		m_HudSkin.m_SpriteHudHammerHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_HAMMER_HIT_DISABLED]);
		m_HudSkin.m_SpriteHudShotgunHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_SHOTGUN_HIT_DISABLED]);
		m_HudSkin.m_SpriteHudGrenadeHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_GRENADE_HIT_DISABLED]);
		m_HudSkin.m_SpriteHudLaserHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_LASER_HIT_DISABLED]);
		m_HudSkin.m_SpriteHudGunHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_GUN_HIT_DISABLED]);
		m_HudSkin.m_SpriteHudDeepFrozen = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_DEEP_FROZEN]);
		m_HudSkin.m_SpriteHudLiveFrozen = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_LIVE_FROZEN]);
		m_HudSkin.m_SpriteHudTeleportGrenade = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_TELEPORT_GRENADE]);
		m_HudSkin.m_SpriteHudTeleportGun = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_TELEPORT_GUN]);
		m_HudSkin.m_SpriteHudTeleportLaser = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_TELEPORT_LASER]);
		m_HudSkin.m_SpriteHudPracticeMode = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_PRACTICE_MODE]);
		m_HudSkin.m_SpriteHudLockMode = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_LOCK_MODE]);
		m_HudSkin.m_SpriteHudTeam0Mode = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_TEAM0_MODE]);
		m_HudSkin.m_SpriteHudDummyHammer = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_DUMMY_HAMMER]);
		m_HudSkin.m_SpriteHudDummyCopy = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_DUMMY_COPY]);

		m_HudSkinLoaded = true;
	}
	ImgInfo.Free();
	if(FallbackImgInfo.has_value())
		FallbackImgInfo.value().Free();
}

void CGameClient::LoadExtrasSkin(const char *pPath, bool AsDir)
{
	auto UnloadExtrasSkin = [this](SClientExtrasSkin &Skin) {
		Graphics()->UnloadTexture(&Skin.m_SpriteParticleSnowflake);
		Graphics()->UnloadTexture(&Skin.m_SpriteParticleSparkle);
		Graphics()->UnloadTexture(&Skin.m_SpritePulley);
		Graphics()->UnloadTexture(&Skin.m_SpriteHectagon);
	};

	CImageAsset LoadedAsset = LoadAssetFromPath(pPath, AsDir, IMAGE_EXTRAS, "extras");
	CImageInfo &ImgInfo = LoadedAsset.m_ImageInfo;
	const bool PngLoaded = LoadedAsset.IsLoaded();
	const bool IsDefault = LoadedAsset.m_IsDefault;
	const bool IsBlankAsset = LoadedAsset.m_IsBlank;
	// 开关打开时 blank 直接按默认图加载（不清空、不再另解码一份回退源），结果等价且省一半解码。
	if(IsBlankAsset && PngLoaded && g_Config.m_QmBlankAssetFallback == 0)
		ClearImageToTransparent(ImgInfo);

	// 为不可见资源准备默认图回退。回退图必须是**同一图集**的默认文件：
	// sprite 的格坐标按各自 set 的网格换算，换成别的图集（列数不同）会取到完全不相干的区域。
	std::optional<CImageInfo> FallbackImgInfo;
	// 只有开关打开时才需要回退来源；关闭时（默认）不解码这张默认图集，省下它的内存与解码时间。
	if(g_Config.m_QmBlankAssetFallback != 0 && PngLoaded && !IsDefault)
	{
		CImageInfo ImgDefaultInfo;
		if(Graphics()->LoadPng(ImgDefaultInfo, g_pData->m_aImages[IMAGE_EXTRAS].m_pFilename, IStorage::TYPE_ALL))
			FallbackImgInfo = std::move(ImgDefaultInfo);
	}
	const bool ValidImage = PngLoaded && Graphics()->CheckImageDivisibility(LoadedAsset.m_aPath, ImgInfo, g_pData->m_aSprites[SPRITE_PART_SNOWFLAKE].m_pSet->m_Gridx, g_pData->m_aSprites[SPRITE_PART_SNOWFLAKE].m_pSet->m_Gridy, true) && Graphics()->IsImageFormatRgba(LoadedAsset.m_aPath, ImgInfo);
	// 回退图是手动管理的 CImageInfo（没有析构函数），而本函数有多条提前返回路径，
	// 统一用这个幂等的 lambda 释放，避免漏掉某条路径造成整张解码图集泄漏。
	auto &&FreeFallback = [&FallbackImgInfo]() {
		if(FallbackImgInfo.has_value())
		{
			FallbackImgInfo.value().Free();
			FallbackImgInfo.reset();
		}
	};
	if(!ValidImage && !IsDefault)
	{
		ImgInfo.Free();
		FreeFallback();
		if(AsDir)
			LoadExtrasSkin("default");
		else
			LoadExtrasSkin(pPath, true);
		return;
	}
	else if(ValidImage)
	{
		SClientExtrasSkin Candidate;
		Candidate.m_SpriteParticleSnowflake = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_SNOWFLAKE]);
		Candidate.m_SpriteParticleSparkle = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_SPARKLE]);
		Candidate.m_SpritePulley = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_PULLEY]);
		Candidate.m_SpriteHectagon = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_HECTAGON]);
		Candidate.m_aSpriteParticles[0] = Candidate.m_SpriteParticleSnowflake;
		Candidate.m_aSpriteParticles[1] = Candidate.m_SpriteParticleSparkle;
		Candidate.m_aSpriteParticles[2] = Candidate.m_SpritePulley;
		Candidate.m_aSpriteParticles[3] = Candidate.m_SpriteHectagon;
		bool CandidateValid = true;
		for(const auto &Texture : Candidate.m_aSpriteParticles)
			CandidateValid &= Texture.IsValid();
		if(CandidateValid)
		{
			if(m_ExtrasSkinLoaded)
				UnloadExtrasSkin(m_ExtrasSkin);
			m_ExtrasSkin = Candidate;
			m_ExtrasSkinLoaded = true;
		}
		else
		{
			UnloadExtrasSkin(Candidate);
			if(IsDefault)
			{
				if(m_ExtrasSkinLoaded)
					UnloadExtrasSkin(m_ExtrasSkin);
				m_ExtrasSkin = {};
				m_ExtrasSkinLoaded = false;
			}
			else
			{
				ImgInfo.Free();
				FreeFallback();
				if(AsDir)
					LoadExtrasSkin("default");
				else
					LoadExtrasSkin(pPath, true);
				return;
			}
		}
	}
	else if(!IsDefault)
	{
		ImgInfo.Free();
		FreeFallback();
		if(AsDir)
			LoadExtrasSkin("default");
		else
			LoadExtrasSkin(pPath, true);
		return;
	}
	else if(IsDefault)
	{
		if(m_ExtrasSkinLoaded)
			UnloadExtrasSkin(m_ExtrasSkin);
		m_ExtrasSkin = {};
		m_ExtrasSkinLoaded = false;
	}
	ImgInfo.Free();
	FreeFallback();
}

void CGameClient::RefreshSkin(const std::shared_ptr<CManagedTeeRenderInfo> &pManagedTeeRenderInfo)
{
	CTeeRenderInfo &TeeInfo = pManagedTeeRenderInfo->TeeRenderInfo();
	const CSkinDescriptor &SkinDescriptor = pManagedTeeRenderInfo->SkinDescriptor();
	pManagedTeeRenderInfo->SetDescriptorRenderInfoReady(false);
	TeeInfo.ResetMissingDescriptorBranches(SkinDescriptor.m_Flags);
	bool SixReady = false;
	bool SevenReady = false;

	if(SkinDescriptor.m_Flags & CSkinDescriptor::FLAG_SIX)
	{
		const CSkin *pSkin = m_Skins.FindOrNullptr(CSkin::IsValidName(SkinDescriptor.m_aSkinName) ? SkinDescriptor.m_aSkinName : "default");
		if(pSkin == nullptr || !CTeeRenderInfo::IsDrawableTexture(pSkin->m_OriginalSkin.m_Body))
		{
			// 目标皮肤尚未加载完成或被卸载，先退回 "default"，避免把空贴图提交为可绘制皮肤。
			pSkin = m_Skins.Find("default");
		}
		if(pSkin != nullptr)
		{
			TeeInfo.Apply(pSkin);
			SixReady = TeeInfo.SixDescriptorReady();
		}
	}

	if(SkinDescriptor.m_Flags & CSkinDescriptor::FLAG_SEVEN)
	{
		for(int Dummy = 0; Dummy < NUM_DUMMIES; Dummy++)
		{
			for(int Part = 0; Part < protocol7::NUM_SKINPARTS; Part++)
			{
				m_Skins7.FindSkinPart(Part, SkinDescriptor.m_aSixup[Dummy].m_aaSkinPartNames[Part], true)->ApplyTo(TeeInfo.m_aSixup[Dummy]);

				if(SkinDescriptor.m_aSixup[Dummy].m_XmasHat)
				{
					TeeInfo.m_aSixup[Dummy].m_HatTexture = m_Skins7.XmasHatTexture();
				}
				else
				{
					TeeInfo.m_aSixup[Dummy].m_HatTexture.Invalidate();
				}

				if(SkinDescriptor.m_aSixup[Dummy].m_BotDecoration)
				{
					TeeInfo.m_aSixup[Dummy].m_BotTexture = m_Skins7.BotDecorationTexture();
				}
				else
				{
					TeeInfo.m_aSixup[Dummy].m_BotTexture.Invalidate();
				}
			}
		}
		SevenReady = TeeInfo.SevenDescriptorReady();
	}
	bool DescriptorRenderInfoReady = SixReady || SevenReady;
	pManagedTeeRenderInfo->SetDescriptorRenderInfoReady(DescriptorRenderInfoReady);

	if(SkinDescriptor.m_Flags != 0 && pManagedTeeRenderInfo->m_RefreshCallback)
	{
		pManagedTeeRenderInfo->m_RefreshCallback();
	}
}

void CGameClient::RefreshSkins(int SkinDescriptorFlags)
{
	dbg_assert(SkinDescriptorFlags != 0, "SkinDescriptorFlags invalid");

	const auto SkinStartLoadTime = time_get_nanoseconds();
	const auto ProgressCallback = [this, SkinStartLoadTime]() {
		// if skin refreshing takes to long, swap to a loading screen
		if(time_get_nanoseconds() - SkinStartLoadTime > 500ms)
		{
			m_Menus.RenderLoading(Localize("Loading skin files"), "", 0);
		}
	};
	if(SkinDescriptorFlags & CSkinDescriptor::FLAG_SIX)
	{
		m_Skins.Refresh(ProgressCallback);
	}
	if(SkinDescriptorFlags & CSkinDescriptor::FLAG_SEVEN)
	{
		// 0.7 异步加载期间正常主循环持续绘制；完成时不能再用耗时阈值补画阻塞式加载页。
		m_Skins7.Refresh([this]() {
			for(const std::shared_ptr<CManagedTeeRenderInfo> &pManagedTeeRenderInfo : m_vpManagedTeeRenderInfos)
			{
				if(pManagedTeeRenderInfo->SkinDescriptor().m_Flags & CSkinDescriptor::FLAG_SEVEN)
					RefreshSkin(pManagedTeeRenderInfo);
			}
		});
	}

	for(std::shared_ptr<CManagedTeeRenderInfo> &pManagedTeeRenderInfo : m_vpManagedTeeRenderInfos)
	{
		if(!(pManagedTeeRenderInfo->SkinDescriptor().m_Flags & SkinDescriptorFlags))
		{
			continue;
		}
		RefreshSkin(pManagedTeeRenderInfo);
	}
}

void CGameClient::OnSkinUpdate(const char *pSkinName)
{
	// If the refreshed skin's name starts with the current skin prefix, we also have to
	// refresh skins matching the unprefixed skin name, e.g. if "santa_cammo" is refreshed
	// with prefix "santa" we need to refresh both "santa_cammo" and "cammo".
	const char *pBaseName = CSkinNameIndex::WithoutPrefix(pSkinName, m_Skins.SkinPrefix());
	const auto NameMatches = [&](const char *pCheckName) {
		return str_utf8_comp_nocase(pCheckName, pSkinName) == 0 ||
		       (pBaseName != nullptr && str_utf8_comp_nocase(pCheckName, pBaseName) == 0);
	};

	for(std::shared_ptr<CManagedTeeRenderInfo> &pManagedTeeRenderInfo : m_vpManagedTeeRenderInfos)
	{
		if(!(pManagedTeeRenderInfo->SkinDescriptor().m_Flags & CSkinDescriptor::FLAG_SIX) ||
			!NameMatches(pManagedTeeRenderInfo->SkinDescriptor().m_aSkinName))
		{
			continue;
		}
		RefreshSkin(pManagedTeeRenderInfo);
	}
}

std::shared_ptr<CManagedTeeRenderInfo> CGameClient::CreateManagedTeeRenderInfo(const CTeeRenderInfo &TeeRenderInfo, const CSkinDescriptor &SkinDescriptor)
{
	std::shared_ptr<CManagedTeeRenderInfo> pManagedTeeRenderInfo = std::make_shared<CManagedTeeRenderInfo>(TeeRenderInfo, SkinDescriptor);
	RefreshSkin(pManagedTeeRenderInfo);
	m_vpManagedTeeRenderInfos.emplace_back(pManagedTeeRenderInfo);
	return pManagedTeeRenderInfo;
}

std::shared_ptr<CManagedTeeRenderInfo> CGameClient::CreateManagedTeeRenderInfo(const CClientData &Client)
{
	if(ShouldHideStreamerSkin(Client.ClientId()))
	{
		CTeeRenderInfo TeeRenderInfo;
		TeeRenderInfo.m_Size = Client.m_RenderInfo.m_Size;
		CSkinDescriptor SkinDescriptor;
		const unsigned ClientSkinDescriptorFlags = Client.ToSkinDescriptor().m_Flags;
		BuildDefaultSkinDescriptor(SkinDescriptor, ClientSkinDescriptorFlags != 0 ? ClientSkinDescriptorFlags : (unsigned)CSkinDescriptor::FLAG_SIX);
		return CreateManagedTeeRenderInfo(TeeRenderInfo, SkinDescriptor);
	}

	return CreateManagedTeeRenderInfo(Client.m_RenderInfo, Client.ToSkinDescriptor());
}

void CGameClient::UpdateManagedTeeRenderInfos()
{
	while(!m_vpManagedTeeRenderInfos.empty())
	{
		auto UnusedInfo = std::find_if(m_vpManagedTeeRenderInfos.begin(), m_vpManagedTeeRenderInfos.end(), [&](const auto &pItem) {
			return pItem.use_count() <= 1;
		});
		if(UnusedInfo == m_vpManagedTeeRenderInfos.end())
		{
			break;
		}
		m_vpManagedTeeRenderInfos.erase(UnusedInfo);
	}
}

void CGameClient::RepairStaleTeeRenderInfos()
{
	// 皮肤贴图被卸载、皮肤容器重建、图形设备重建这些路径只要漏掉一次通知，
	// 引用旧句柄的渲染信息就会一直把 Tee 画成没有贴图的实心块（表现就是纯白块，且一直不恢复）。
	// 这里每帧校验句柄是否还活着，失效就按当前皮肤重新解析；解析不到会走既有的 default 皮肤回退。
	// 绘制期还有一层兜底（CRenderTools 只画存活句柄），因此白块最多存在一帧。
	IGraphics *pGraphics = Graphics();
	const auto RepairManagedInfo = [this, pGraphics](const std::shared_ptr<CManagedTeeRenderInfo> &pManagedTeeRenderInfo) {
		if(!pManagedTeeRenderInfo->TeeRenderInfo().HasStaleTexture(pGraphics))
			return;
		if(pManagedTeeRenderInfo->m_StaleRepairAttempts < 3)
		{
			++pManagedTeeRenderInfo->m_StaleRepairAttempts;
			log_info("skins", "stale tee render info repaired: skin='%s' flags=%u attempt=%d",
				pManagedTeeRenderInfo->m_SkinDescriptor.m_aSkinName, pManagedTeeRenderInfo->m_SkinDescriptor.m_Flags,
				pManagedTeeRenderInfo->m_StaleRepairAttempts);
		}
		RefreshSkin(pManagedTeeRenderInfo);
	};
	for(const std::shared_ptr<CManagedTeeRenderInfo> &pManagedTeeRenderInfo : m_vpManagedTeeRenderInfos)
	{
		RepairManagedInfo(pManagedTeeRenderInfo);
	}
	// 客户端渲染信息是托管信息的副本：托管信息已经刷新、副本还留着旧句柄时，副本要自己重解析
	// （UpdateRenderInfo 会把失效的上一份判为不可复用，转而走 default 皮肤回退）。
	for(CClientData &ClientData : m_aClients)
	{
		if(!ClientData.m_Active || ClientData.m_pSkinInfo == nullptr)
			continue;
		if(!ClientData.m_RenderInfo.HasStaleTexture(pGraphics))
			continue;
		if(ClientData.m_pSkinInfo->m_StaleRepairAttempts < 3)
		{
			++ClientData.m_pSkinInfo->m_StaleRepairAttempts;
			log_info("skins", "stale client tee render info repaired: skin='%s' flags=%u attempt=%d",
				ClientData.m_pSkinInfo->m_SkinDescriptor.m_aSkinName, ClientData.m_pSkinInfo->m_SkinDescriptor.m_Flags,
				ClientData.m_pSkinInfo->m_StaleRepairAttempts);
		}
		ClientData.UpdateRenderInfo();
	}
}

void CGameClient::CollectManagedTeeRenderInfos(const std::function<void(const char *pSkinName)> &ActiveSkinAcceptor)
{
	for(const std::shared_ptr<CManagedTeeRenderInfo> &pManagedTeeRenderInfo : m_vpManagedTeeRenderInfos)
	{
		if((pManagedTeeRenderInfo->m_SkinDescriptor.m_Flags & CSkinDescriptor::FLAG_SIX) &&
			CSkin::IsValidName(pManagedTeeRenderInfo->m_SkinDescriptor.m_aSkinName))
		{
			ActiveSkinAcceptor(pManagedTeeRenderInfo->m_SkinDescriptor.m_aSkinName);
		}
	}
	for(const CClientData &ClientData : m_aClients)
	{
		if(CSkin::IsValidName(ClientData.m_RenderInfoSkinDescriptor.m_aSkinName))
			ActiveSkinAcceptor(ClientData.m_RenderInfoSkinDescriptor.m_aSkinName);
	}
}

void CGameClient::ConchainRefreshSkins(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CGameClient *pThis = static_cast<CGameClient *>(pUserData);
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments() && pThis->m_Menus.IsInit())
	{
		pThis->RefreshSkins(CSkinDescriptor::FLAG_SIX);
	}
}

void CGameClient::ConchainRefreshEventSkins(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CGameClient *pThis = static_cast<CGameClient *>(pUserData);
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments() && pThis->m_Menus.IsInit())
	{
		pThis->m_Skins.RefreshEventSkins();
		pThis->RefreshSkins(CSkinDescriptor::FLAG_SIX);
	}
}

static bool UnknownMapSettingCallback(const char *pCommand, void *pUser)
{
	return true;
}

void CGameClient::LoadMapSettings()
{
	IEngineMap *pMap = Kernel()->RequestInterface<IEngineMap>();
	m_MapBugs = CMapBugs::Create(Client()->GetCurrentMap(), 0, SHA256_DIGEST{});

	// Reset Tunezones
	for(int TuneZone = 0; TuneZone < TuneZone::NUM; TuneZone++)
	{
		TuningList()[TuneZone] = CTuningParams::DEFAULT;
		TuningList()[TuneZone].Set("gun_curvature", 0);
		TuningList()[TuneZone].Set("gun_speed", 1400);
		TuningList()[TuneZone].Set("shotgun_curvature", 0);
		TuningList()[TuneZone].Set("shotgun_speed", 500);
		TuningList()[TuneZone].Set("shotgun_speeddiff", 0);
	}

	if(!pMap || !pMap->IsLoaded())
	{
		return;
	}

	m_MapBugs = CMapBugs::Create(Client()->GetCurrentMap(), pMap->Size(), pMap->Sha256());

	// Load map tunings
	int Start, Num;
	pMap->GetType(MAPITEMTYPE_INFO, &Start, &Num);
	for(int i = Start; i < Start + Num; i++)
	{
		int ItemId;
		CMapItemInfoSettings *pItem = (CMapItemInfoSettings *)pMap->GetItem(i, nullptr, &ItemId);
		int ItemSize = pMap->GetItemSize(i);
		if(!pItem || ItemId != 0)
			continue;

		if(ItemSize < (int)sizeof(CMapItemInfoSettings))
			break;
		if(!(pItem->m_Settings > -1))
			break;

		const int SettingsIndex = pItem->m_Settings;
		const void *pSettings = pMap->GetData(SettingsIndex);
		// 碰撞模块在本张地图的生命周期内借用这些数据块。
		const bool BorrowedByCollision =
			pSettings &&
			(pSettings == m_Collision.GameLayer() ||
				pSettings == m_Collision.TeleLayer() ||
				pSettings == m_Collision.SpeedupLayer() ||
				pSettings == m_Collision.FrontLayer() ||
				pSettings == m_Collision.SwitchLayer() ||
				pSettings == m_Collision.TuneLayer());
		if(pSettings)
		{
			const int Size = pMap->GetDataSize(SettingsIndex);
			IConsole *pConsole = Console();
			pConsole->SetUnknownCommandCallback(UnknownMapSettingCallback, nullptr);
			ForEachMapSetting(static_cast<const char *>(pSettings), Size, [pConsole](const char *pCommand) {
				pConsole->ExecuteLine(pCommand, IConsole::CLIENT_ID_GAME);
			});
			pConsole->SetUnknownCommandCallback(IConsole::EmptyUnknownCommandCallback, nullptr);
		}
		if(!BorrowedByCollision)
			pMap->UnloadData(SettingsIndex);
		break;
	}
}

void CGameClient::ConTuneParam(IConsole::IResult *pResult, void *pUserData)
{
	CGameClient *pSelf = (CGameClient *)pUserData;
	const char *pParamName = pResult->GetString(0);
	if(pResult->NumArguments() == 2)
	{
		float NewValue = pResult->GetFloat(1);
		pSelf->TuningList()[0].Set(pParamName, NewValue);
	}
}

void CGameClient::ConTuneZone(IConsole::IResult *pResult, void *pUserData)
{
	CGameClient *pSelf = (CGameClient *)pUserData;
	int List = pResult->GetInteger(0);
	const char *pParamName = pResult->GetString(1);
	float NewValue = pResult->GetFloat(2);

	if(List >= 0 && List < TuneZone::NUM)
		pSelf->TuningList()[List].Set(pParamName, NewValue);
}

void CGameClient::ConMapbug(IConsole::IResult *pResult, void *pUserData)
{
	CGameClient *pSelf = (CGameClient *)pUserData;
	const char *pMapBugName = pResult->GetString(0);

	switch(pSelf->m_MapBugs.Update(pMapBugName))
	{
	case EMapBugUpdate::OK:
		break;
	case EMapBugUpdate::OVERRIDDEN:
		log_debug("mapbugs", "map-internal setting overridden by database");
		break;
	case EMapBugUpdate::NOTFOUND:
		log_debug("mapbugs", "unknown map bug '%s', ignoring", pMapBugName);
		break;
	default:
		dbg_assert_failed("unreachable");
	}
}

void CGameClient::ConchainMenuMap(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CGameClient *pSelf = (CGameClient *)pUserData;
	if(pResult->NumArguments())
	{
		if(str_comp(g_Config.m_ClMenuMap, pResult->GetString(0)) != 0)
		{
			str_copy(g_Config.m_ClMenuMap, pResult->GetString(0));
			pSelf->m_MenuBackground.LoadMenuBackground();
		}
	}
	else
	{
		pfnCallback(pResult, pCallbackUserData);
	}
}

void CGameClient::DummyResetInput()
{
	if(!Client()->DummyConnected())
		return;

	if((m_DummyInput.m_Fire & 1) != 0)
		m_DummyInput.m_Fire++;
	m_DummyInput.m_Fire &= INPUT_STATE_MASK;

	m_Controls.ResetInput(!g_Config.m_ClDummy);
	m_Controls.m_aInputData[!g_Config.m_ClDummy].m_Hook = 0;
	m_Controls.m_aInputData[!g_Config.m_ClDummy].m_Fire = m_DummyInput.m_Fire;

	m_DummyInput = m_Controls.m_aInputData[!g_Config.m_ClDummy];
}

bool CGameClient::CanDisplayWarning() const
{
	return m_Menus.CanDisplayWarning();
}

CNetObjHandler *CGameClient::GetNetObjHandler()
{
	return &m_NetObjHandler;
}

protocol7::CNetObjHandler *CGameClient::GetNetObjHandler7()
{
	return &m_NetObjHandler7;
}

void CGameClient::SnapCollectEntities()
{
	int NumSnapItems = Client()->SnapNumItems(IClient::SNAP_CURRENT);

	// 两个容器都只 clear 不销毁：容量跨帧复用，排序与关联均在原地完成，
	// 避免每帧为实体列表与扩展信息重新分配。
	m_vSnapEntities.clear();
	m_vSnapEntityExtensionsScratch.clear();

	for(int Index = 0; Index < NumSnapItems; Index++)
	{
		const IClient::CSnapItem Item = Client()->SnapGetItem(IClient::SNAP_CURRENT, Index);
		if(Item.m_Type == NETOBJTYPE_ENTITYEX)
			m_vSnapEntityExtensionsScratch.push_back({Item, nullptr});
		else if(Item.m_Type == NETOBJTYPE_PICKUP || Item.m_Type == NETOBJTYPE_DDNETPICKUP || Item.m_Type == NETOBJTYPE_LASER || Item.m_Type == NETOBJTYPE_DDNETLASER || Item.m_Type == NETOBJTYPE_PROJECTILE || Item.m_Type == NETOBJTYPE_DDRACEPROJECTILE || Item.m_Type == NETOBJTYPE_DDNETPROJECTILE)
			m_vSnapEntities.push_back({Item, nullptr});
	}

	QmAttachSnapshotEntityExtensions(m_vSnapEntities, m_vSnapEntityExtensionsScratch);
}

void CGameClient::HandleMultiView()
{
	bool IsTeamZero = IsMultiViewIdSet();
	bool Init = false;
	vec2 MinPos, MaxPos;
	float SumVel = 0.0f;
	int AmountPlayers = 0;

	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		// look at players who are vanished
		if(m_MultiView.m_aVanish[ClientId])
		{
			// not in freeze anymore and the delay is over
			if(m_MultiView.m_aLastFreeze[ClientId] + 6.0f <= Client()->LocalTime() && m_aClients[ClientId].m_FreezeEnd == 0)
			{
				m_MultiView.m_aVanish[ClientId] = false;
				m_MultiView.m_aLastFreeze[ClientId] = 0.0f;
			}
		}

		// we look at team 0 and the player is not in the spec list
		if(IsTeamZero && !m_aMultiViewId[ClientId])
			continue;

		// player is vanished
		if(m_MultiView.m_aVanish[ClientId])
			continue;

		// the player is not in the team we are spectating
		if(m_Teams.Team(ClientId) != m_MultiViewTeam)
			continue;

		vec2 PlayerPos;
		if(m_Snap.m_aCharacters[ClientId].m_Active)
			PlayerPos = m_aClients[ClientId].m_RenderPos;
		else if(m_aClients[ClientId].m_Spec) // tee is in spec
			PlayerPos = m_aClients[ClientId].m_SpecChar;
		else
			continue;

		// player is far away and frozen
		if(distance(m_MultiView.m_OldPos, PlayerPos) > 1100 && m_aClients[ClientId].m_FreezeEnd != 0)
		{
			// check if the player is frozen for more than 3 seconds, if so vanish them
			if(m_MultiView.m_aLastFreeze[ClientId] == 0.0f)
			{
				m_MultiView.m_aLastFreeze[ClientId] = Client()->LocalTime();
			}
			else if(m_MultiView.m_aLastFreeze[ClientId] + 3.0f <= Client()->LocalTime())
			{
				m_MultiView.m_aVanish[ClientId] = true;
				// player we want to be vanished is our "main" tee, so lets switch the tee
				if(ClientId == m_Snap.m_SpecInfo.m_SpectatorId)
					m_Spectator.Spectate(FindFirstMultiViewId());
			}
		}
		else if(m_MultiView.m_aLastFreeze[ClientId] != 0)
		{
			m_MultiView.m_aLastFreeze[ClientId] = 0;
		}

		// set the minimum and maximum position
		if(!Init)
		{
			MinPos = PlayerPos;
			MaxPos = PlayerPos;
			Init = true;
		}
		else
		{
			MinPos.x = std::min(MinPos.x, PlayerPos.x);
			MaxPos.x = std::max(MaxPos.x, PlayerPos.x);
			MinPos.y = std::min(MinPos.y, PlayerPos.y);
			MaxPos.y = std::max(MaxPos.y, PlayerPos.y);
		}

		// sum up the velocity of all players we are spectating
		const CNetObj_Character &CurrentCharacter = m_Snap.m_aCharacters[ClientId].m_Cur;
		SumVel += length(vec2(CurrentCharacter.m_VelX / 256.0f, CurrentCharacter.m_VelY / 256.0f)) * 50.0f / 32.0f;
		AmountPlayers++;
	}

	// if we have found no players, we disable multi view
	if(AmountPlayers == 0)
	{
		if(m_MultiView.m_SecondChance == 0.0f)
		{
			m_MultiView.m_SecondChance = Client()->LocalTime() + 0.3f;
		}
		else if(m_MultiView.m_SecondChance < Client()->LocalTime())
		{
			ResetMultiView();
		}
		return;
	}
	else if(m_MultiView.m_SecondChance != 0.0f)
	{
		m_MultiView.m_SecondChance = 0.0f;
	}

	// if we only have one tee that's in the list, we activate solo-mode
	m_MultiView.m_Solo = std::count(std::begin(m_aMultiViewId), std::end(m_aMultiViewId), true) == 1;

	vec2 TargetPos = vec2((MinPos.x + MaxPos.x) / 2.0f, (MinPos.y + MaxPos.y) / 2.0f);
	// dont hide the position hud if its only one player
	m_MultiViewShowHud = AmountPlayers == 1;
	// get the average velocity
	float AvgVel = std::clamp(SumVel / AmountPlayers, 0.0f, 1000.0f);

	if(m_MultiView.m_OldPersonalZoom == m_MultiViewPersonalZoom)
		m_Camera.SetZoom(CalculateMultiViewZoom(MinPos, MaxPos, AvgVel), g_Config.m_ClMultiViewZoomSmoothness, false);
	else
		m_Camera.SetZoom(CalculateMultiViewZoom(MinPos, MaxPos, AvgVel), 50, false);

	m_Snap.m_SpecInfo.m_Position = m_MultiView.m_OldPos + ((TargetPos - m_MultiView.m_OldPos) * CalculateMultiViewMultiplier(TargetPos));
	m_MultiView.m_OldPos = m_Snap.m_SpecInfo.m_Position;
	m_Snap.m_SpecInfo.m_UsePosition = true;
}

bool CGameClient::InitMultiView(int Team)
{
	float Width, Height;
	CleanMultiViewIds();
	m_MultiView.m_IsInit = true;
	m_MultiView.m_SecondChance = 0.0f;
	m_MultiView.m_OldCameraDistance = 0.0f;
	m_MultiView.m_OldPos = m_Camera.m_Center;
	m_MultiView.m_OldPersonalZoom = m_MultiViewPersonalZoom;

	// get the current view coordinates
	Graphics()->CalcScreenParams(Graphics()->GameScreenAspect(), m_Camera.m_Zoom, &Width, &Height);
	vec2 AxisX = vec2(m_Camera.m_Center.x - (Width / 2.0f), m_Camera.m_Center.x + (Width / 2.0f));
	vec2 AxisY = vec2(m_Camera.m_Center.y - (Height / 2.0f), m_Camera.m_Center.y + (Height / 2.0f));

	if(Team > 0)
	{
		m_MultiViewTeam = Team;
		for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
			m_aMultiViewId[ClientId] = m_Teams.Team(ClientId) == Team;
	}
	else
	{
		// we want to allow spectating players in teams directly if there is no other team on screen
		// to do that, -1 is used temporarily for "we don't know which team to spectate yet"
		m_MultiViewTeam = -1;

		int Count = 0;
		for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
		{
			vec2 PlayerPos;

			// get the position of the player
			if(m_Snap.m_aCharacters[ClientId].m_Active)
				PlayerPos = vec2(m_Snap.m_aCharacters[ClientId].m_Cur.m_X, m_Snap.m_aCharacters[ClientId].m_Cur.m_Y);
			else if(m_aClients[ClientId].m_Spec)
				PlayerPos = m_aClients[ClientId].m_SpecChar;
			else
				continue;

			if(PlayerPos.x == 0 || PlayerPos.y == 0)
				continue;

			// skip players that aren't in view
			if(PlayerPos.x <= AxisX.x || PlayerPos.x >= AxisX.y || PlayerPos.y <= AxisY.x || PlayerPos.y >= AxisY.y)
				continue;

			if(m_MultiViewTeam == -1)
			{
				// use the current player's team for now, but it might switch to team 0 if any other team is found
				m_MultiViewTeam = m_Teams.Team(ClientId);
			}
			else if(m_MultiViewTeam != 0 && m_Teams.Team(ClientId) != m_MultiViewTeam)
			{
				// mismatched teams; remove all previously added players again and switch to team 0 instead
				std::fill_n(m_aMultiViewId, ClientId, false);
				m_MultiViewTeam = 0;
			}

			m_aMultiViewId[ClientId] = true;
			Count++;
		}

		// might still be -1 if not a single player was in view; fallback to team 0 in that case
		if(m_MultiViewTeam == -1)
			m_MultiViewTeam = 0;

		// we are spectating only one player
		m_MultiView.m_Solo = Count == 1;
	}

	if(IsMultiViewIdSet())
	{
		int SpectatorId = m_Snap.m_SpecInfo.m_SpectatorId;
		vec2 CurPosition(m_Camera.m_Center);
		if(SpectatorId != SPEC_FREEVIEW)
		{
			const CNetObj_Character &CurCharacter = m_Snap.m_aCharacters[SpectatorId].m_Cur;
			CurPosition.x = CurCharacter.m_X;
			CurPosition.y = CurCharacter.m_Y;
		}

		QmSpectatorSelection::CClosest Closest(CurPosition);
		for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
		{
			if(!m_Snap.m_apPlayerInfos[ClientId] || m_Snap.m_apPlayerInfos[ClientId]->m_Team == TEAM_SPECTATORS || m_Teams.Team(ClientId) != m_MultiViewTeam)
				continue;

			vec2 PlayerPos;
			if(m_Snap.m_aCharacters[ClientId].m_Active)
				PlayerPos = vec2(m_aClients[ClientId].m_RenderPos.x, m_aClients[ClientId].m_RenderPos.y);
			else if(m_aClients[ClientId].m_Spec) // tee is in spec
				PlayerPos = m_aClients[ClientId].m_SpecChar;
			else
				continue;

			Closest.Consider(ClientId, PlayerPos);
		}

		if(Closest.SelectedId() >= 0)
			m_Spectator.Spectate(Closest.SelectedId());
	}

	return IsMultiViewIdSet();
}

float CGameClient::CalculateMultiViewMultiplier(vec2 TargetPos)
{
	float MaxCameraDist = 200.0f;
	float MinCameraDist = 20.0f;
	float MaxVel = g_Config.m_ClMultiViewSensitivity / 150.0f;
	float MinVel = 0.007f;
	float CurrentCameraDistance = distance(m_MultiView.m_OldPos, TargetPos);
	float UpperLimit = 1.0f;

	if(m_MultiView.m_Teleported && CurrentCameraDistance <= 100.0f)
		m_MultiView.m_Teleported = false;

	// somebody got teleported very likely
	if((m_MultiView.m_Teleported || CurrentCameraDistance - m_MultiView.m_OldCameraDistance > 100.0f) && m_MultiView.m_OldCameraDistance != 0.0f)
	{
		UpperLimit = 0.1f; // dont try to compensate it by flickering
		m_MultiView.m_Teleported = true;
	}
	m_MultiView.m_OldCameraDistance = CurrentCameraDistance;

	return std::clamp(MapValue(MaxCameraDist, MinCameraDist, MaxVel, MinVel, CurrentCameraDistance), MinVel, UpperLimit);
}

float CGameClient::CalculateMultiViewZoom(vec2 MinPos, vec2 MaxPos, float Vel)
{
	float Ratio = Graphics()->GameScreenAspect();
	float ZoomX = 0.0f, ZoomY;

	// only calc two axis if the aspect ratio is not 1:1
	if(Ratio != 1.0f)
		ZoomX = (0.001309f - 0.000328f * Ratio) * (MaxPos.x - MinPos.x) + (0.741413f - 0.032959f * Ratio);

	// calculate the according zoom with linear function
	ZoomY = 0.001309f * (MaxPos.y - MinPos.y) + 0.741413f;
	// choose the highest zoom
	float Zoom = std::max(ZoomX, ZoomY);
	// zoom out to maximum 10 percent of the current zoom for 70 velocity
	float Diff = std::clamp(MapValue(70.0f, 15.0f, Zoom * 0.10f, 0.0f, Vel), 0.0f, Zoom * 0.10f);
	// zoom should stay between 1.1 and 20.0
	Zoom = std::clamp(Zoom + Diff, 1.1f, 20.0f);
	// dont go below default zoom
	Zoom = std::max(CCamera::ZoomStepsToValue(g_Config.m_ClDefaultZoom - 10), Zoom);
	// add the user preference
	Zoom -= Zoom * 0.1f * m_MultiViewPersonalZoom;
	m_MultiView.m_OldPersonalZoom = m_MultiViewPersonalZoom;

	return Zoom;
}

float CGameClient::MapValue(float MaxValue, float MinValue, float MaxRange, float MinRange, float Value)
{
	return (MaxRange - MinRange) / (MaxValue - MinValue) * (Value - MinValue) + MinRange;
}

void CGameClient::ResetMultiView()
{
	m_Camera.SetZoom(CCamera::ZoomStepsToValue(g_Config.m_ClDefaultZoom - 10), g_Config.m_ClSmoothZoomTime, true);
	m_MultiViewPersonalZoom = 0.0f;
	m_MultiViewActivated = false;
	m_MultiView.m_Solo = false;
	m_MultiView.m_IsInit = false;
	m_MultiView.m_Teleported = false;
	m_MultiView.m_OldCameraDistance = 0.0f;
}

void CGameClient::CleanMultiViewIds()
{
	std::fill(std::begin(m_aMultiViewId), std::end(m_aMultiViewId), false);
	std::fill(std::begin(m_MultiView.m_aLastFreeze), std::end(m_MultiView.m_aLastFreeze), 0.0f);
	std::fill(std::begin(m_MultiView.m_aVanish), std::end(m_MultiView.m_aVanish), false);
}

void CGameClient::CleanMultiViewId(int ClientId)
{
	if(ClientId >= MAX_CLIENTS || ClientId < 0)
		return;

	m_aMultiViewId[ClientId] = false;
	m_MultiView.m_aLastFreeze[ClientId] = 0.0f;
	m_MultiView.m_aVanish[ClientId] = false;
}

bool CGameClient::IsMultiViewIdSet()
{
	return std::any_of(std::begin(m_aMultiViewId), std::end(m_aMultiViewId), [](bool IsSet) { return IsSet; });
}

int CGameClient::FindFirstMultiViewId()
{
	int ClientId = -1;
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(m_aMultiViewId[i] && !m_MultiView.m_aVanish[i])
			return i;
	}
	return ClientId;
}

void CGameClient::OnSaveCodeNetMessage(const CNetMsg_Sv_SaveCode *pMsg)
{
	char aBuf[512];
	if(pMsg->m_pError[0] != '\0')
		m_Chat.AddLine(-1, TEAM_ALL, pMsg->m_pError);

	int State = pMsg->m_State;
	if(State == SAVESTATE_PENDING)
	{
		if(pMsg->m_pCode[0] == '\0')
		{
			str_format(aBuf, sizeof(aBuf),
				Localize("Team save in progress. You'll be able to load with '/load %s'"),
				pMsg->m_pGeneratedCode);
		}
		else
		{
			str_format(aBuf, sizeof(aBuf),
				Localize("Team save in progress. You'll be able to load with '/load %s' if save is successful or with '/load %s' if it fails"),
				pMsg->m_pCode,
				pMsg->m_pGeneratedCode);
		}
		m_Chat.AddLine(-1, TEAM_ALL, aBuf);
	}
	else if(State == SAVESTATE_DONE)
	{
		if(pMsg->m_pServerName[0] == '\0')
		{
			str_format(aBuf, sizeof(aBuf),
				"Team successfully saved by %s. Use '/load %s' to continue",
				pMsg->m_pSaveRequester,
				pMsg->m_pCode[0] ? pMsg->m_pCode : pMsg->m_pGeneratedCode);
		}
		else
		{
			str_format(aBuf, sizeof(aBuf),
				"Team successfully saved by %s. Use '/load %s' on %s to continue",
				pMsg->m_pSaveRequester,
				pMsg->m_pCode[0] ? pMsg->m_pCode : pMsg->m_pGeneratedCode,
				pMsg->m_pServerName);
		}
		m_Chat.AddLine(-1, TEAM_ALL, aBuf);
	}
	else if(State == SAVESTATE_FALLBACKFILE)
	{
		if(pMsg->m_pServerName[0] == '\0')
		{
			str_format(aBuf, sizeof(aBuf),
				Localize("Team successfully saved by %s. The database connection failed, using generated save code instead to avoid collisions. Use '/load %s' to continue"),
				pMsg->m_pSaveRequester,
				pMsg->m_pGeneratedCode);
		}
		else
		{
			str_format(aBuf, sizeof(aBuf),
				Localize("Team successfully saved by %s. The database connection failed, using generated save code instead to avoid collisions. Use '/load %s' on %s to continue"),
				pMsg->m_pSaveRequester,
				pMsg->m_pGeneratedCode,
				pMsg->m_pServerName);
		}
		m_Chat.AddLine(-1, TEAM_ALL, aBuf);
	}
	else if(State == SAVESTATE_ERROR)
	{
		m_Chat.AddLine(-1, TEAM_ALL, Localize("Save failed!"));
	}

	if(State != SAVESTATE_PENDING && State != SAVESTATE_ERROR && Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		StoreSave(pMsg->m_pTeamMembers, pMsg->m_pCode[0] ? pMsg->m_pCode : pMsg->m_pGeneratedCode);
	}
}

void CGameClient::StoreSave(const char *pTeamMembers, const char *pGeneratedCode) const
{
	static constexpr const char *SAVES_HEADER[] = {
		"Time",
		"Players",
		"Map",
		"Code",
	};

	char aTimestamp[20];
	str_timestamp_format(aTimestamp, sizeof(aTimestamp), FORMAT_SPACE);

	const bool SavesFileExists = Storage()->FileExists(SAVES_FILE, IStorage::TYPE_SAVE);
	IOHANDLE File = Storage()->OpenFile(SAVES_FILE, IOFLAG_APPEND, IStorage::TYPE_SAVE);
	if(!File)
	{
		log_error("saves", "Failed to open the saves file '%s'", SAVES_FILE);
		return;
	}

	const char *apColumns[std::size(SAVES_HEADER)] = {
		aTimestamp,
		pTeamMembers,
		Client()->GetCurrentMap(),
		pGeneratedCode,
	};

	if(!SavesFileExists)
	{
		CsvWrite(File, std::size(SAVES_HEADER), SAVES_HEADER);
	}
	CsvWrite(File, std::size(SAVES_HEADER), apColumns);
	const bool Written = io_flush(File) == 0 && io_error(File) == 0;
	const int CloseResult = io_close(File);
	if(!Written || CloseResult != 0)
		log_error("saves", "Failed to write the saves file '%s'", SAVES_FILE);
}

// TClient

bool CGameClient::CheckNewInput()
{
	return m_Controls.CheckNewInput();
}

bool CGameClient::IsFastInputActive() const
{
	return m_TClient.IsFastInputActive();
}

void CGameClient::SetConnectInfo(const NETADDR *pAddress)
{
	m_ConnectServerInfo = std::nullopt;
	if(!pAddress)
		return;
	const auto *pEntry = ServerBrowser()->Find(*pAddress);
	if(!pEntry)
		return;
	m_ConnectServerInfo = pEntry->m_Info;
	const CNetObj_GameInfoEx GameInfoEx = {.m_Version = 0};
	m_GameInfo = GetGameInfo(&GameInfoEx, 0, &*m_ConnectServerInfo);
	// 服务器浏览器信息已经能确定 entities 槽位；连接和地图下载期间就启动
	// 预热，避免首次进服在资源准备帧同步构建四层实体纹理。
	m_MapImages.PrewarmEntitiesForGameInfo(m_GameInfo);
}

// Q1menG Client Recognition Functions
void CGameClient::ClearQ1menGSyncMarks()
{
	std::fill(std::begin(m_aQ1menGSyncMarkUntil), std::end(m_aQ1menGSyncMarkUntil), 0);
	std::fill(std::begin(m_aQ1menGSyncFootParticlesEnabled), std::end(m_aQ1menGSyncFootParticlesEnabled), false);
	std::fill(std::begin(m_aQ1menGSyncRemoteParticlesEnabled), std::end(m_aQ1menGSyncRemoteParticlesEnabled), false);
	std::fill(std::begin(m_aQ1menGSyncClientBrands), std::end(m_aQ1menGSyncClientBrands), EClientBrand::NONE);
	for(auto &aQid : m_aaQ1menGSyncQid)
		aQid[0] = '\0';
}

void CGameClient::MarkQ1menGSyncClient(int ClientId, int64_t ExpireTick, bool FootParticlesEnabled, bool RemoteParticlesEnabled, const char *pQid, EClientBrand ClientBrand)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	if(ExpireTick <= 0)
		return;
	m_aQ1menGSyncMarkUntil[ClientId] = maximum(m_aQ1menGSyncMarkUntil[ClientId], ExpireTick);
	m_aQ1menGSyncFootParticlesEnabled[ClientId] = FootParticlesEnabled;
	m_aQ1menGSyncRemoteParticlesEnabled[ClientId] = RemoteParticlesEnabled;
	m_aQ1menGSyncClientBrands[ClientId] = ClientBrand == EClientBrand::NONE ? EClientBrand::QM : ClientBrand;
	if(pQid && pQid[0] != '\0')
		str_copy(m_aaQ1menGSyncQid[ClientId], pQid, sizeof(m_aaQ1menGSyncQid[ClientId]));
}

bool CGameClient::IsQ1menGClientRecognized(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;

	const int64_t Now = time_get();
	if(m_aQ1menGSyncMarkUntil[ClientId] > Now)
		return true;
	return false;
}

const char *CGameClient::GetQ1menGClientQid(int ClientId) const
{
	if(!IsQ1menGClientRecognized(ClientId))
		return "";
	return m_aaQ1menGSyncQid[ClientId];
}

bool CGameClient::ShouldRenderQ1menGRemoteFootParticles(int ClientId) const
{
	if(!IsQ1menGClientRecognized(ClientId))
		return false;

	return m_aQ1menGSyncRemoteParticlesEnabled[ClientId] && m_aQ1menGSyncFootParticlesEnabled[ClientId];
}

void CGameClient::ClearQmVoiceSyncMarks()
{
	std::fill(std::begin(m_aQmVoiceSyncMarkUntil), std::end(m_aQmVoiceSyncMarkUntil), 0);
}

void CGameClient::MarkQmVoiceSupportedClient(int ClientId, int64_t ExpireTick)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	if(ExpireTick <= 0)
		return;
	m_aQmVoiceSyncMarkUntil[ClientId] = maximum(m_aQmVoiceSyncMarkUntil[ClientId], ExpireTick);
}

bool CGameClient::IsQmVoiceSupportedClient(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;

	return m_aQmVoiceSyncMarkUntil[ClientId] > time_get();
}

void CGameClient::ClearQmDeveloperMarks()
{
	std::fill(std::begin(m_aQmDeveloperMarkUntil), std::end(m_aQmDeveloperMarkUntil), 0);
	std::fill(std::begin(m_aQmDeveloperRainbow), std::end(m_aQmDeveloperRainbow), false);
	mem_zero(m_aaQmDeveloperMarkName, sizeof(m_aaQmDeveloperMarkName));
}

void CGameClient::MarkQmDeveloperClient(int ClientId, const char *pPlayerName, int64_t ExpireTick, bool Rainbow)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pPlayerName || pPlayerName[0] == '\0' || ExpireTick <= 0)
		return;
	m_aQmDeveloperMarkUntil[ClientId] = maximum(m_aQmDeveloperMarkUntil[ClientId], ExpireTick);
	m_aQmDeveloperRainbow[ClientId] = Rainbow;
	str_copy(m_aaQmDeveloperMarkName[ClientId], pPlayerName);
}

bool CGameClient::IsQmDeveloperAuthenticated(int ClientId) const
{
	return ClientId >= 0 && ClientId < MAX_CLIENTS &&
	       IsQmDeveloperMarkCurrent(
		       m_aClients[ClientId].m_Active,
		       m_aaQmDeveloperMarkName[ClientId],
		       m_aClients[ClientId].m_aName,
		       m_aQmDeveloperMarkUntil[ClientId],
		       time_get());
}

bool CGameClient::IsQmDeveloperRainbow(int ClientId) const
{
	return IsQmDeveloperAuthenticated(ClientId) && m_aQmDeveloperRainbow[ClientId];
}

void CGameClient::ClearClientBrands()
{
	for(auto &aName : m_aaClientBrandNames)
		aName[0] = '\0';
	std::fill(std::begin(m_aClientBrands), std::end(m_aClientBrands), EClientBrand::NONE);
}

EClientBrand CGameClient::ClientBrand(const char *pName) const
{
	if(!pName || pName[0] == '\0')
		return EClientBrand::NONE;
	for(int Entry = 0; Entry < MAX_CLIENTS; ++Entry)
	{
		if(m_aClientBrands[Entry] != EClientBrand::NONE && str_comp(m_aaClientBrandNames[Entry], pName) == 0)
			return m_aClientBrands[Entry];
	}
	const int64_t Now = time_get();
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
	{
		if(m_aQ1menGSyncMarkUntil[ClientId] > Now && m_aQ1menGSyncClientBrands[ClientId] != EClientBrand::NONE && m_aClients[ClientId].m_Active && str_comp(m_aClients[ClientId].m_aName, pName) == 0)
			return m_aQ1menGSyncClientBrands[ClientId];
	}
	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		const int ClientId = m_aLocalIds[Dummy];
		if(ClientId >= 0 && ClientId < MAX_CLIENTS && m_aClients[ClientId].m_Active && str_comp(m_aClients[ClientId].m_aName, pName) == 0)
			return EClientBrand::QM;
	}
	return EClientBrand::NONE;
}
