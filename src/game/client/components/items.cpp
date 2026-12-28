/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "items.h"

#include <base/math.h>

#include <engine/demo.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <generated/client_data.h>
#include <generated/protocol.h>

#include <game/client/components/effects.h>
#include <game/client/components/qmclient/collision_position.h>
#include <game/client/components/qmclient/item_render_math.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/qm_laser_render.h>
#include <game/client/components/qmclient/shadow_gun_replay.h>
#include <game/client/components/tclient/fast_practice.h>
#include <game/client/gameclient.h>
#include <game/client/laser_data.h>
#include <game/client/pickup_data.h>
#include <game/client/prediction/entities/door.h>
#include <game/client/prediction/entities/dragger.h>
#include <game/client/prediction/entities/laser.h>
#include <game/client/prediction/entities/pickup.h>
#include <game/client/prediction/entities/plasma.h>
#include <game/client/prediction/entities/practice_light.h>
#include <game/client/prediction/entities/projectile.h>
#include <game/client/projectile_data.h>
#include <game/mapitems.h>

#include <cmath>

void CItems::RenderProjectile(const CProjectileData *pCurrent, int ItemId, const CScreenRect &ScreenRect, int ViewTick)
{
	if(!pCurrent->HasValidStart())
		return;
	int CurWeapon = std::clamp(pCurrent->m_Type, 0, NUM_WEAPONS - 1);
	const bool AllowEffects = ViewTick < 0 && !GameClient()->IsRenderingDummyMiniMap();
	const SQmFocusModeDecisions Focus = GetQmFocusModeDecisions();

	// get positions
	float Curvature = 0;
	float Speed = 0;
	const CTuningParams *pTuning = GameClient()->GetTuning(pCurrent->m_TuneZone);
	if(CurWeapon == WEAPON_GRENADE)
	{
		Curvature = pTuning->m_GrenadeCurvature;
		Speed = pTuning->m_GrenadeSpeed;
	}
	else if(CurWeapon == WEAPON_SHOTGUN)
	{
		Curvature = pTuning->m_ShotgunCurvature;
		Speed = pTuning->m_ShotgunSpeed;
	}
	else if(CurWeapon == WEAPON_GUN)
	{
		Curvature = pTuning->m_GunCurvature;
		Speed = pTuning->m_GunSpeed;
	}

	bool LocalPlayerInGame = false;

	if(GameClient()->m_Snap.m_pLocalInfo)
		LocalPlayerInGame = GameClient()->m_aClients[GameClient()->m_Snap.m_pLocalInfo->m_ClientId].m_Team != TEAM_SPECTATORS;

	static float s_LastGameTickTime = Client()->GameTickTime(g_Config.m_ClDummy);
	if(GameClient()->m_Snap.m_pGameInfoObj && !(GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED))
		s_LastGameTickTime = Client()->GameTickTime(g_Config.m_ClDummy);

	bool IsOtherTeam = (ViewTick < 0 && pCurrent->m_ExtraInfo && pCurrent->m_Owner >= 0 && GameClient()->IsOtherTeam(pCurrent->m_Owner));

	int PredictionTick = Client()->GetPredictionTick();

	const auto &Practice = GameClient()->m_FastPractice;
	float Ct;
	if(ViewTick >= 0)
		Ct = (QmItemTickDelta(ViewTick, pCurrent->m_StartTick) + GameClient()->m_Ghost.ManualRenderIntra()) / (float)Client()->GameTickSpeed();
	else if(!GameClient()->IsRenderingDummyMiniMap() && Practice.PracticeWorldClockActive())
		Ct = (QmItemTickDelta(Practice.PracticeTick(), pCurrent->m_StartTick, -1) + Practice.PracticeIntraTick()) / (float)Client()->GameTickSpeed();
	else if(GameClient()->Predict() && GameClient()->AntiPingGrenade() && LocalPlayerInGame && !IsOtherTeam)
		Ct = (QmItemTickDelta(PredictionTick, pCurrent->m_StartTick, -1) + Client()->PredIntraGameTick(g_Config.m_ClDummy)) / (float)Client()->GameTickSpeed();
	else
		Ct = QmItemTickDelta(Client()->PrevGameTick(g_Config.m_ClDummy), pCurrent->m_StartTick) / (float)Client()->GameTickSpeed() + s_LastGameTickTime;
	if(Ct < 0)
	{
		if(ViewTick < 0 && Ct > -s_LastGameTickTime / 2)
		{
			// Fixup the timing which might be screwed during demo playback because
			// s_LastGameTickTime depends on the system timer, while the other part
			// (Client()->PrevGameTick(g_Config.m_ClDummy) - pCurrent->m_StartTick) / (float)Client()->GameTickSpeed()
			// is virtually constant (for projectiles fired on the current game tick):
			// (x - (x+2)) / 50 = -0.04
			//
			// We have a strict comparison for the passed time being more than the time between ticks
			// if(CurtickStart > m_Info.m_CurrentTime) in CDemoPlayer::Update()
			// so on the practice the typical value of s_LastGameTickTime varies from 0.02386 to 0.03999
			// which leads to Ct from -0.00001 to -0.01614.
			// Round up those to 0.0 to fix missing rendering of the projectile.
			Ct = 0;
		}
		else
		{
			return; // projectile haven't been shot yet
		}
	}

	vec2 Pos = CalcPos(pCurrent->m_StartPos, pCurrent->m_StartVel, Curvature, Speed, Ct);
	if(!QmCollision::CanRoundPosition(Pos) || !ScreenRect.Inside(Pos))
		return;
	vec2 PrevPos = CalcPos(pCurrent->m_StartPos, pCurrent->m_StartVel, Curvature, Speed, Ct - 0.001f);
	if(!QmCollision::CanRoundPosition(PrevPos))
		return;

	float Alpha = 1.0f;
	if(IsOtherTeam)
	{
		Alpha = g_Config.m_ClShowOthersAlpha / 100.0f;
	}

	vec2 Vel = Pos - PrevPos;

	// add particle for this projectile
	// don't check for validity of the projectile for the current weapon here, so particle effects are rendered for mod compatibility
	if(CurWeapon == WEAPON_GRENADE)
	{
		if(AllowEffects && !Focus.m_HideExplosionEffects)
			GameClient()->m_Effects.SmokeTrail(Pos, Vel * -1, Alpha, 0.0f);
		static float s_Time = 0.0f;
		static float s_LastLocalTime = LocalTime();
		s_Time += (LocalTime() - s_LastLocalTime) * GameClient()->GetAnimationPlaybackSpeed();
		s_LastLocalTime = LocalTime();
		Graphics()->QuadsSetRotation((ViewTick >= 0 ? Ct : s_Time) * pi * 2 * 2 + ItemId);
	}
	else
	{
		if(AllowEffects)
			GameClient()->m_Effects.BulletTrail(Pos, Alpha, 0.0f);

		if(length(Vel) > 0.00001f)
			Graphics()->QuadsSetRotation(angle(Vel));
		else
			Graphics()->QuadsSetRotation(0);
	}

	if(GameClient()->m_GameSkin.m_aSpriteWeaponProjectiles[CurWeapon].IsValid())
	{
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpriteWeaponProjectiles[CurWeapon]);
		Graphics()->SetColor(1.f, 1.f, 1.f, Alpha);
		Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_aProjectileOffset[CurWeapon], Pos.x, Pos.y);
	}
}

void CItems::RenderPickup(const CNetObj_Pickup *pPrev, const CNetObj_Pickup *pCurrent, bool IsPredicted, int Flags, int ViewTick)
{
	if(!QmCollision::CanRoundPosition(vec2(pPrev->m_X, pPrev->m_Y)) || !QmCollision::CanRoundPosition(vec2(pCurrent->m_X, pCurrent->m_Y)))
		return;
	int CurWeapon = std::clamp(pCurrent->m_Subtype, 0, NUM_WEAPONS - 1);
	const bool AllowEffects = ViewTick < 0 && !GameClient()->IsRenderingDummyMiniMap();
	int QuadOffset = 2;
	float IntraTick = IsPredicted ? Client()->PredIntraGameTick(g_Config.m_ClDummy) : Client()->IntraGameTick(g_Config.m_ClDummy);
	vec2 Pos = mix(vec2(pPrev->m_X, pPrev->m_Y), vec2(pCurrent->m_X, pCurrent->m_Y), IntraTick);
	if(pCurrent->m_Type == POWERUP_HEALTH)
	{
		QuadOffset = m_PickupHealthOffset;
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpritePickupHealth);
	}
	else if(pCurrent->m_Type == POWERUP_FREEZE)
	{
		QuadOffset = m_PickupFreezeOffset;
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpritePickupFreeze);
	}
	else if(pCurrent->m_Type == POWERUP_ARMOR)
	{
		QuadOffset = m_PickupArmorOffset;
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpritePickupArmor);
	}
	else if(pCurrent->m_Type == POWERUP_WEAPON)
	{
		QuadOffset = m_aPickupWeaponOffset[CurWeapon];
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpritePickupWeapons[CurWeapon]);
	}
	else if(pCurrent->m_Type == POWERUP_NINJA)
	{
		QuadOffset = m_PickupNinjaOffset;
		if(AllowEffects)
		{
			if(Flags & PICKUPFLAG_ROTATE)
				GameClient()->m_Effects.PowerupShine(Pos, vec2(18, 96), 1.0f);
			else
				GameClient()->m_Effects.PowerupShine(Pos, vec2(96, 18), 1.0f);
		}

		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpritePickupNinja);
	}
	else if(pCurrent->m_Type >= POWERUP_ARMOR_SHOTGUN && pCurrent->m_Type <= POWERUP_ARMOR_LASER)
	{
		QuadOffset = m_aPickupWeaponArmorOffset[pCurrent->m_Type - POWERUP_ARMOR_SHOTGUN];
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpritePickupWeaponArmor[pCurrent->m_Type - POWERUP_ARMOR_SHOTGUN]);
	}
	else
	{
		return;
	}
	Graphics()->QuadsSetRotation(0);
	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);

	vec2 Scale = vec2(1, 1);
	if(Flags & PICKUPFLAG_XFLIP)
		Scale.x = -Scale.x;

	if(Flags & PICKUPFLAG_YFLIP)
		Scale.y = -Scale.y;

	if(Flags & PICKUPFLAG_ROTATE)
	{
		Graphics()->QuadsSetRotation(90.f * (pi / 180));
		std::swap(Scale.x, Scale.y);

		if(pCurrent->m_Type == POWERUP_NINJA)
		{
			if(Flags & PICKUPFLAG_XFLIP)
				Pos.y += 10.0f;
			else
				Pos.y -= 10.0f;
		}
	}
	else
	{
		if(pCurrent->m_Type == POWERUP_NINJA)
		{
			if(Flags & PICKUPFLAG_XFLIP)
				Pos.x += 10.0f;
			else
				Pos.x -= 10.0f;
		}
	}

	static float s_Time = 0.0f;
	static float s_LastLocalTime = LocalTime();
	float Offset = Pos.y / 32.0f + Pos.x / 32.0f;
	s_Time += (LocalTime() - s_LastLocalTime) * GameClient()->GetAnimationPlaybackSpeed();
	s_LastLocalTime = LocalTime();
	const float Time = ViewTick >= 0 ? (ViewTick + GameClient()->m_Ghost.ManualRenderIntra()) / Client()->GameTickSpeed() : s_Time;
	Pos += direction(Time * 2.0f + Offset) * 2.5f;

	Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, QuadOffset, Pos.x, Pos.y, Scale.x, Scale.y);
	Graphics()->QuadsSetRotation(0);
}

void CItems::RenderFlags()
{
	for(int Flag = 0; Flag < GameClient()->m_Snap.m_NumFlags; ++Flag)
	{
		RenderFlag(GameClient()->m_Snap.m_apPrevFlags[Flag], GameClient()->m_Snap.m_apFlags[Flag],
			GameClient()->m_Snap.m_pPrevGameDataObj, GameClient()->m_Snap.m_pGameDataObj);
	}
}

void CItems::RenderFlag(const CNetObj_Flag *pPrev, const CNetObj_Flag *pCurrent, const CNetObj_GameData *pPrevGameData, const CNetObj_GameData *pCurGameData)
{
	vec2 Pos = mix(vec2(pPrev->m_X, pPrev->m_Y), vec2(pCurrent->m_X, pCurrent->m_Y), Client()->IntraGameTick(g_Config.m_ClDummy));
	if(pCurGameData)
	{
		int FlagCarrier = (pCurrent->m_Team == TEAM_RED) ? pCurGameData->m_FlagCarrierRed : pCurGameData->m_FlagCarrierBlue;
		// use the flagcarriers position if available
		if(FlagCarrier >= 0 && GameClient()->m_Snap.m_aCharacters[FlagCarrier].m_Active)
			Pos = GameClient()->m_aClients[FlagCarrier].m_RenderPos;

		// make sure that the flag isn't interpolated between capture and return
		if(pPrevGameData &&
			((pCurrent->m_Team == TEAM_RED && pPrevGameData->m_FlagCarrierRed != pCurGameData->m_FlagCarrierRed) ||
				(pCurrent->m_Team == TEAM_BLUE && pPrevGameData->m_FlagCarrierBlue != pCurGameData->m_FlagCarrierBlue)))
			Pos = vec2(pCurrent->m_X, pCurrent->m_Y);
	}

	float Size = 42.0f;
	int QuadOffset;
	if(pCurrent->m_Team == TEAM_RED)
	{
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpriteFlagRed);
		QuadOffset = m_RedFlagOffset;
	}
	else
	{
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpriteFlagBlue);
		QuadOffset = m_BlueFlagOffset;
	}
	Graphics()->QuadsSetRotation(0.0f);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, QuadOffset, Pos.x, Pos.y - Size * 0.75f);
}

void CItems::RenderLaser(const CLaserData *pCurrent, bool IsPredicted, float AlphaScale, int ViewTick)
{
	int Type = std::clamp(pCurrent->m_Type, -1, NUM_LASERTYPES - 1);
	int ColorIn, ColorOut;
	switch(Type)
	{
	case LASERTYPE_RIFLE:
		ColorOut = g_Config.m_ClLaserRifleOutlineColor;
		ColorIn = g_Config.m_ClLaserRifleInnerColor;
		break;
	case LASERTYPE_SHOTGUN:
		ColorOut = g_Config.m_ClLaserShotgunOutlineColor;
		ColorIn = g_Config.m_ClLaserShotgunInnerColor;
		break;
	case LASERTYPE_DOOR:
		ColorOut = g_Config.m_ClLaserDoorOutlineColor;
		ColorIn = g_Config.m_ClLaserDoorInnerColor;
		break;
	case LASERTYPE_FREEZE:
		ColorOut = g_Config.m_ClLaserFreezeOutlineColor;
		ColorIn = g_Config.m_ClLaserFreezeInnerColor;
		break;
	case LASERTYPE_DRAGGER:
		ColorOut = g_Config.m_ClLaserDraggerOutlineColor;
		ColorIn = g_Config.m_ClLaserDraggerInnerColor;
		break;
	case LASERTYPE_GUN:
	case LASERTYPE_PLASMA:
		if(pCurrent->m_Subtype == LASERGUNTYPE_FREEZE || pCurrent->m_Subtype == LASERGUNTYPE_EXPFREEZE)
		{
			ColorOut = g_Config.m_ClLaserFreezeOutlineColor;
			ColorIn = g_Config.m_ClLaserFreezeInnerColor;
		}
		else
		{
			ColorOut = g_Config.m_ClLaserRifleOutlineColor;
			ColorIn = g_Config.m_ClLaserRifleInnerColor;
		}
		break;
	default:
		ColorOut = g_Config.m_ClLaserRifleOutlineColor;
		ColorIn = g_Config.m_ClLaserRifleInnerColor;
	}

	bool IsOtherTeam = (ViewTick < 0 && pCurrent->m_ExtraInfo && pCurrent->m_Owner >= 0 && GameClient()->IsOtherTeam(pCurrent->m_Owner));

	float Alpha = 1.0f;
	if(IsOtherTeam)
		Alpha = g_Config.m_ClShowOthersAlpha / 100.0f;
	Alpha *= std::clamp(AlphaScale, 0.0f, 1.0f);

	const ColorRGBA OuterColor = color_cast<ColorRGBA>(ColorHSLA(ColorOut).WithAlpha(Alpha));
	const ColorRGBA InnerColor = color_cast<ColorRGBA>(ColorHSLA(ColorIn).WithAlpha(Alpha));

	float Ticks;
	float TicksHead = Client()->GameTick(g_Config.m_ClDummy);
	if(ViewTick >= 0)
	{
		// 回放暂停时 ManualRenderIntra 冻结，激光不能再跟着本地实时相位闪动。
		const float Intra = GameClient()->m_Ghost.ManualRenderIntra();
		Ticks = Type == LASERTYPE_DOOR ? 1.0f : QmItemTickDelta(ViewTick, pCurrent->m_StartTick) + Intra;
		TicksHead = (float)ViewTick + Intra;
	}
	else if(IsPredicted && !GameClient()->IsRenderingDummyMiniMap() && GameClient()->m_FastPractice.PracticeWorldClockActive())
	{
		const auto &Practice = GameClient()->m_FastPractice;
		Ticks = Type == LASERTYPE_DOOR ? 1.0f : QmItemTickDelta(Practice.PracticeTick(), pCurrent->m_StartTick) + Practice.PracticeIntraTick();
		TicksHead = (float)Practice.PracticeTick() + Practice.PracticeIntraTick();
	}
	else if(Type == LASERTYPE_DOOR)
	{
		Ticks = 1.0f;
	}
	else if(IsPredicted)
	{
		int PredictionTick = Client()->GetPredictionTick();
		Ticks = QmItemTickDelta(PredictionTick, pCurrent->m_StartTick) + Client()->PredIntraGameTick(g_Config.m_ClDummy);
		TicksHead += Client()->PredIntraGameTick(g_Config.m_ClDummy);
	}
	else
	{
		Ticks = QmItemTickDelta(Client()->GameTick(g_Config.m_ClDummy), pCurrent->m_StartTick) + Client()->IntraGameTick(g_Config.m_ClDummy);
		TicksHead += Client()->IntraGameTick(g_Config.m_ClDummy);
	}

	if(Type == LASERTYPE_DRAGGER)
	{
		const float Speed = ((((pCurrent->m_Subtype >> 1) % 3) * 4.0f) + 1) * ((pCurrent->m_Subtype & 1) ? -1 : 1);
		TicksHead *= Speed;
		// 每个拉扯器的转向和转速独立，直接从当前相位回推，不在多个地图实体间共用轨迹。
		if(g_Config.m_QmGlintExtrasBlur && g_Config.m_QmGlintExtrasStrength && std::isfinite(TicksHead))
		{
			const float Turn = Speed * Client()->GameTickSpeed() * GameClient()->GetAnimationPlaybackSpeed() * g_Config.m_QmGlintExtrasExposure * 0.001f;
			float X, Y;
			Graphics()->GetSpriteScale(SPRITE_PART_PULLEY, X, Y);
			qm_glint::CBatch Batch(*Graphics());
			for(int Orb = 0; Orb < 3; ++Orb)
			{
				const float Phase = Orb * 120.0f + TicksHead;
				const vec2 Offset = rotate(vec2(10, 0), Phase);
				const vec2 Delta = Offset - rotate(vec2(10, 0), Phase - Turn);
				const qm_glint::SPose Pose{pCurrent->m_From + Offset, vec2(15 * X, 15 * X), TicksHead + Orb * pi * 2.0f / 3.0f, OuterColor.a};
				GameClient()->m_Glint.Blur(*Graphics(), qm_glint::EXTRAS, SPRITE_PART_PULLEY - SPRITE_PART_SNOWFLAKE,
					GameClient()->m_ExtrasSkin.m_SpritePulley, Pose, {Delta, Turn}, OuterColor.WithAlpha(1), &Batch);
			}
		}
	}
	RenderLaser(pCurrent->m_From, pCurrent->m_To, OuterColor, InnerColor, Ticks, TicksHead, Type, g_Config.m_QmLaserGlowIntensity);
}

void CItems::RenderLaser(vec2 From, vec2 Pos, ColorRGBA OuterColor, ColorRGBA InnerColor, float TicksBody, float TicksHead, int Type, float GlowIntensity) const
{
	const float Len = distance(Pos, From);
	if(!std::isfinite(Len) || !std::isfinite(TicksBody) || !std::isfinite(TicksHead))
		return;

	const bool Weapon = Type == LASERTYPE_RIFLE || Type == LASERTYPE_SHOTGUN;
	const int TuneZone = Weapon && Client()->State() == IClient::STATE_ONLINE && GameClient()->m_GameWorld.m_WorldConfig.m_UseTuneZones ? Collision()->IsTune(Collision()->GetMapIndex(From)) : 0;
	const float Delay = Weapon ? GameClient()->GetTuning(TuneZone)->m_LaserBounceDelay : CTuningParams::DEFAULT.m_LaserBounceDelay;
	const int TickSpeed = std::max(1, Client()->GameTickSpeed());
	const float Ia = 1.0f - QmLaserFadeProgress(TicksBody, TickSpeed, Delay);
	const ColorRGBA CoreColor(1.0f, 1.0f, 1.0f, InnerColor.a);
	const bool UseEnhancedLaser = g_Config.m_QmLaserEnhanced && GlowIntensity >= 0.0f;
	std::optional<qm_laser::SLaser> Optics;
	if(UseEnhancedLaser)
	{
		Optics = qm_laser::PrepareLaser(From, Pos, OuterColor, InnerColor, TicksBody, TicksHead, TickSpeed, Ia, Type, {
																      static_cast<qm_laser::EStyle>(g_Config.m_QmLaserStyle),
																      GlowIntensity / 100.0f,
																      g_Config.m_QmLaserSize / 100.0f,
																      g_Config.m_QmLaserAlpha / 100.0f,
																      g_Config.m_QmLaserPulseSpeed / 100.0f,
																      g_Config.m_QmLaserPulseAmplitude / 100.0f,
																      g_Config.m_QmLaserRoundCaps != 0,
															      });
		if(!Optics)
			return;
	}

	Graphics()->BlendNormal();
	if(Optics)
		qm_laser::DrawLaserPass(*Graphics(), *Optics, qm_laser::EPass::NORMAL);
	else if(Len > 0.0f)
	{
		const vec2 Dir = normalize_pre_length(Pos - From, Len);

		Graphics()->TextureClear();
		Graphics()->QuadsBegin();

		// do outline
		Graphics()->SetColor(OuterColor);
		vec2 Out = vec2(Dir.y, -Dir.x) * (7.0f * Ia);

		IGraphics::CFreeformItem Freeform(
			From - Out, From + Out,
			Pos - Out, Pos + Out);
		Graphics()->QuadsDrawFreeform(&Freeform, 1);

		// do inner
		Out = vec2(Dir.y, -Dir.x) * (5.0f * Ia);
		vec2 ExtraOutlinePos = Dir;
		vec2 ExtraOutlineFrom = Type == LASERTYPE_DOOR ? vec2(0, 0) : Dir;
		Graphics()->SetColor(InnerColor); // center

		Freeform = IGraphics::CFreeformItem(
			From - Out + ExtraOutlineFrom, From + Out + ExtraOutlineFrom,
			Pos - Out - ExtraOutlinePos,
			Pos + Out - ExtraOutlinePos);
		Graphics()->QuadsDrawFreeform(&Freeform, 1);

		// 未开启增强时，圆角端点仍可独立使用。
		if(g_Config.m_QmLaserRoundCaps)
		{
			const float OutlineWidth = 7.0f * Ia;
			const float InnerWidth = 5.0f * Ia;
			Graphics()->SetColor(OuterColor);
			Graphics()->DrawCircle(From.x, From.y, OutlineWidth, 16);
			Graphics()->DrawCircle(Pos.x, Pos.y, OutlineWidth, 16);
			Graphics()->SetColor(InnerColor);
			Graphics()->DrawCircle(From.x, From.y, InnerWidth, 16);
			Graphics()->DrawCircle(Pos.x, Pos.y, InnerWidth, 16);
		}

		Graphics()->QuadsEnd();
	}

	// DDNet entity beams reuse the laser rendering path, but their endpoints are
	// not normal laser impact splats. Keep these branches aligned with upstream:
	// door draws the blocker at Pos, dragger draws the pulley/orbs at From, and
	// freeze draws the hectagon/snowflake at Pos. The generic splat below is only
	// for weapon lasers and other non-entity laser types.
	if(Type == LASERTYPE_DOOR)
	{
		Graphics()->TextureClear();
		Graphics()->QuadsSetRotation(0.0f);
		Graphics()->SetColor(OuterColor);
		Graphics()->RenderQuadContainerEx(m_ItemsQuadContainerIndex, m_DoorHeadOffset, 1, Pos.x - 8.0f, Pos.y - 8.0f);
		Graphics()->SetColor(InnerColor);
		Graphics()->RenderQuadContainerEx(m_ItemsQuadContainerIndex, m_DoorHeadOffset, 1, Pos.x - 6.0f, Pos.y - 6.0f, 6.0f / 8.0f, 6.0f / 8.0f);
	}
	else if(Type == LASERTYPE_DRAGGER)
	{
		if(g_Config.m_QmGlintExtrasEnabled)
		{
			float X, Y;
			Graphics()->GetSpriteScale(SPRITE_PART_PULLEY, X, Y);
			const vec2 Size(20 * X, 20 * X);
			qm_glint::CBatch Batch(*Graphics());
			auto Draw = [&](vec2 Center, vec2 Extent, float Rotation) {
				GameClient()->m_Glint.Draw(*Graphics(), qm_glint::EXTRAS, SPRITE_PART_PULLEY - SPRITE_PART_SNOWFLAKE,
					{Center, Extent, Rotation, OuterColor.a}, Client()->GlobalTime(), false, &Batch);
			};
			if(Len > 0.0f)
				Draw(From, Size, 0);
			for(int Orb = 0; Orb < 3; ++Orb)
				Draw(From + rotate(vec2(10, 0), Orb * 120.0f + TicksHead), Size * 0.75f, TicksHead + Orb * pi * 2.0f / 3.0f);
		}
		Graphics()->TextureSet(GameClient()->m_ExtrasSkin.m_SpritePulley);
		for(int Inner = 0; Inner < 2; ++Inner)
		{
			Graphics()->SetColor(Inner ? InnerColor : OuterColor);
			float Size = Inner ? 4.0f / 5.0f : 1.0f;
			if(Len > 0.0f)
			{
				Graphics()->QuadsSetRotation(0.0f);
				Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_PulleyHeadOffset, From.x, From.y, Size, Size);
			}

			Size = Inner ? 0.75f - 1.0f / 5.0f : 0.75f;
			for(int Orb = 0; Orb < 3; ++Orb)
			{
				vec2 Offset(10.0f, 0.0f);
				Offset = rotate(Offset, Orb * 120.0f + TicksHead);
				Graphics()->QuadsSetRotation(TicksHead + Orb * pi * 2.0f / 3.0f);
				Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_PulleyHeadOffset, From.x + Offset.x, From.y + Offset.y, Size, Size);
			}
		}
	}
	else if(Type == LASERTYPE_FREEZE)
	{
		const float Pulsation = qm_laser::FreezePulsation(TicksHead);
		const float Angle = angle(Pos - From);
		if(g_Config.m_QmGlintExtrasEnabled)
		{
			float X, Y;
			Graphics()->GetSpriteScale(SPRITE_PART_HECTAGON, X, Y);
			const vec2 Size = vec2(20 * X, 20 * X) * Pulsation;
			GameClient()->m_Glint.Draw(*Graphics(), qm_glint::EXTRAS, SPRITE_PART_HECTAGON - SPRITE_PART_SNOWFLAKE,
				{Pos, Size * (6.0f / 5.0f), Angle, OuterColor.a}, Client()->GlobalTime());
		}
		Graphics()->TextureSet(GameClient()->m_ExtrasSkin.m_SpriteHectagon);
		Graphics()->QuadsSetRotation(Angle);
		Graphics()->SetColor(OuterColor);
		Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_FreezeHeadOffset, Pos.x, Pos.y, 6.0f / 5.0f * Pulsation, 6.0f / 5.0f * Pulsation);
		if(g_Config.m_QmGlintExtrasEnabled)
		{
			float X, Y;
			Graphics()->GetSpriteScale(SPRITE_PART_HECTAGON, X, Y);
			GameClient()->m_Glint.Draw(*Graphics(), qm_glint::EXTRAS, 0,
				{Pos, vec2(20 * X, 20 * X) * Pulsation, Angle, CoreColor.a}, Client()->GlobalTime());
			Graphics()->QuadsSetRotation(Angle);
		}
		Graphics()->TextureSet(GameClient()->m_ExtrasSkin.m_SpriteParticleSnowflake);
		Graphics()->SetColor(CoreColor);
		Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_FreezeHeadOffset, Pos.x, Pos.y, Pulsation, Pulsation);
	}
	else
	{
		const SQmLaserSplatFrame SplatFrame = QmLaserSplatFrame(TicksHead);
		const int CurParticle = SplatFrame.m_Index;
		if(qm_glint::Style(g_Config, qm_glint::PARTICLES).Active())
		{
			const float Size = Optics ? 22 * Optics->m_ImpactScale : 24.0f;
			const int Variant = SPRITE_PART_SPLAT01 - SPRITE_PART_SLICE + CurParticle;
			const qm_glint::SPose Pose{Pos, vec2(Size, Size), SplatFrame.m_Rotation, Optics ? Optics->m_Settings.m_Opacity : OuterColor.a};
			if(g_Config.m_QmGlintParticlesBlur)
			{
				const float Dt = TickSpeed * GameClient()->GetAnimationPlaybackSpeed() * g_Config.m_QmGlintParticlesExposure * 0.001f;
				const float Turn = SplatFrame.m_Rotation - QmLaserSplatFrame(TicksHead - Dt).m_Rotation;
				GameClient()->m_Glint.Blur(*Graphics(), qm_glint::PARTICLES, Variant, GameClient()->m_ParticlesSkin.m_aSpriteParticleSplat[CurParticle],
					Pose, {vec2(0, 0), Turn}, OuterColor.WithAlpha(1));
			}
			GameClient()->m_Glint.Draw(*Graphics(), qm_glint::PARTICLES, Variant, Pose, Client()->GlobalTime());
		}

		if(Optics)
		{
			qm_laser::DrawLaserPass(*Graphics(), *Optics, qm_laser::EPass::ADDITIVE);
			const float Opacity = Optics->m_Settings.m_Opacity;
			if(Opacity > 0.0f)
			{
				Graphics()->TextureSet(GameClient()->m_ParticlesSkin.m_aSpriteParticleSplat[CurParticle]);
				Graphics()->QuadsSetRotation(SplatFrame.m_Rotation);

				const float OuterScale = (22.0f / 24.0f) * Optics->m_ImpactScale;
				Graphics()->SetColor(Optics->m_Palette.m_Halo.WithMultipliedAlpha(0.42f * Opacity));
				Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_aParticleSplatOffset[CurParticle], Pos.x, Pos.y, OuterScale, OuterScale);

				const float InnerScale = (15.0f / 24.0f) * Optics->m_ImpactScale;
				Graphics()->SetColor(Optics->m_Palette.m_HotCore.WithMultipliedAlpha(0.86f * Opacity));
				Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_aParticleSplatOffset[CurParticle], Pos.x, Pos.y, InnerScale, InnerScale);
			}
		}
		else
		{
			Graphics()->TextureSet(GameClient()->m_ParticlesSkin.m_aSpriteParticleSplat[CurParticle]);
			Graphics()->QuadsSetRotation(SplatFrame.m_Rotation);
			Graphics()->SetColor(OuterColor);
			Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_aParticleSplatOffset[CurParticle], Pos.x, Pos.y);
			Graphics()->SetColor(InnerColor);
			Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_aParticleSplatOffset[CurParticle], Pos.x, Pos.y, 20.f / 24.f, 20.f / 24.f);
		}
	}

	if(Optics && (Type == LASERTYPE_DOOR || Type == LASERTYPE_DRAGGER || Type == LASERTYPE_FREEZE))
		qm_laser::DrawLaserPass(*Graphics(), *Optics, qm_laser::EPass::ADDITIVE);
	Graphics()->BlendNormal();
	Graphics()->QuadsSetRotation(0.0f);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
}

void CItems::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	const bool RenderingMini = GameClient()->IsRenderingDummyMiniMap();
	bool IsSuper = GameClient()->IsLocalCharSuper();
	int Ticks = Client()->GameTick(g_Config.m_ClDummy) % Client()->GameTickSpeed();
	bool BlinkingPickup = (Ticks % 22) < 4;
	bool BlinkingGun = (Ticks % 22) < 4;
	bool BlinkingDragger = (Ticks % 22) < 4;
	bool BlinkingProj = (Ticks % 20) < 2;
	bool BlinkingProjEx = (Ticks % 6) < 2;
	bool BlinkingLight = (Ticks % 6) < 2;
	int PlayableSwitcherTeam = GameClient()->SwitchStateTeam();
	int DraggerStartTick = std::max((Client()->GameTick(g_Config.m_ClDummy) / 7) * 7, Client()->GameTick(g_Config.m_ClDummy) - 4);
	int GunStartTick = (Client()->GameTick(g_Config.m_ClDummy) / 7) * 7;

	bool UsePredicted = !RenderingMini && GameClient()->Predict() && GameClient()->AntiPingGunfire();
	// 查看模式下主世界快照属于仍在运行的服务器会话，不能叠到回放画面上；
	// 机关由只读回放世界/录制时间线按播放头单独绘制。
	const bool ViewModeActive = !RenderingMini && GameClient()->ReplaySessionStatus().ViewMode();
	// 练习分支从地图图层重建整张地图的拾取物，服务器快照只是主世界的局部子集；
	// 练习期间拾取物以分支世界为唯一绘制源，避免“能捡到但看不见”。
	// 抛射物与玩家激光同理：主世界 Tee 被隐藏后，快照里的散弹烟雾/爆炸与
	// 激光仍会留在画面上，必须整组改由分支世界绘制。
	const bool PracticeBranchWorld = !RenderingMini && GameClient()->m_FastPractice.PracticeWorldClockActive();
	// 主世界/练习分支只读可玩画布；影子开关由 DrawMechanismWorld()
	// 使用 m_RankGhost.ViewSwitchers() 和只读机关世界另行叠加。
	auto &aPlayableSwitchers = GameClient()->PlayableSwitchers();

	CScreenRect ScreenRectLaser = Graphics()->GetScreen();
	CScreenRect ScreenRectProjectile = ScreenRectLaser;
	CScreenRect ScreenRectPickup = ScreenRectLaser;

	constexpr float TileSize = 64.0f;
	ScreenRectProjectile.Expand(TileSize);
	ScreenRectLaser.Expand(TileSize / 2.0f);
	ScreenRectPickup.Expand(1.75f * TileSize, 0.75f * TileSize);

	auto IsLaserInside = [&](const CLaserData &LaserData) -> bool {
		if(!LaserData.HasValidPositions())
			return false;
		const vec2 &From = LaserData.m_From;
		const vec2 &To = LaserData.m_To;
		return !((From.x < ScreenRectLaser.m_TopLeft.x && To.x < ScreenRectLaser.m_TopLeft.x) || (From.x > ScreenRectLaser.m_BottomRight.x && To.x > ScreenRectLaser.m_BottomRight.x) ||
			 (From.y < ScreenRectLaser.m_TopLeft.y && To.y < ScreenRectLaser.m_TopLeft.y) || (From.y > ScreenRectLaser.m_BottomRight.y && To.y > ScreenRectLaser.m_BottomRight.y));
	};

	if(!RenderingMini && GameClient()->m_RankGhost.HasRecordedWorld())
	{
		// 录制世界里的机关对象同样要按回放开关状态显隐/折叠：服务器快照给的是
		// 完整门长度，若不折叠就会出现“应该打开的门仍挡在画面里”。
		const std::vector<SSwitchers> *pViewSwitchers = GameClient()->m_RankGhost.ViewSwitchers();
		const std::vector<SSwitchers> &ViewSwitcherStates = pViewSwitchers != nullptr ? *pViewSwitchers : aPlayableSwitchers;
		const int ViewSwitchTeam = std::clamp(GameClient()->m_RankGhost.ViewSwitchTeam() >= 0 ?
							      GameClient()->m_RankGhost.ViewSwitchTeam() :
							      PlayableSwitcherTeam,
			(int)TEAM_FLOCK, (int)NUM_DDRACE_TEAMS - 1);
		const auto ViewSwitchInactive = [&](int SwitchNumber) {
			return SwitchNumber > 0 && SwitchNumber < (int)ViewSwitcherStates.size() &&
			       !ViewSwitcherStates[SwitchNumber].m_aStatus[ViewSwitchTeam];
		};
		const int Tick = GameClient()->m_Ghost.ManualTimeline().ToAbsolute(GameClient()->m_Ghost.ManualPlaybackTick());
		const int ViewTicks = std::max(0, GameClient()->m_Ghost.ManualPlaybackTick()) % Client()->GameTickSpeed();
		const bool ViewBlinkingPickup = (ViewTicks % 22) < 4;
		const bool ViewBlinkingGun = (ViewTicks % 22) < 4;
		const bool ViewBlinkingDragger = (ViewTicks % 22) < 4;
		const bool ViewBlinkingProj = (ViewTicks % 20) < 2;
		const bool ViewBlinkingProjEx = (ViewTicks % 6) < 2;
		const bool ViewBlinkingLight = (ViewTicks % 6) < 2;
		const int ViewDraggerStartTick = Tick - (ViewTicks - std::max((ViewTicks / 7) * 7, ViewTicks - 4));
		const int ViewGunStartTick = Tick - (ViewTicks - (ViewTicks / 7) * 7);
		for(const auto &Item : GameClient()->m_RankGhost.ViewRecordedItems(Tick))
		{
			if(const auto *pProjectile = std::get_if<CProjectileData>(&Item.m_Data))
			{
				if(ViewSwitchInactive(pProjectile->m_SwitchNumber) &&
					(pProjectile->m_Explosive ? ViewBlinkingProjEx : ViewBlinkingProj))
					continue;
				RenderProjectile(pProjectile, Item.m_Id, ScreenRectProjectile, Tick);
			}
			else if(const auto *pLaser = std::get_if<CLaserData>(&Item.m_Data))
			{
				CLaserData Data = *pLaser;
				if(!IsLaserInside(Data))
					continue;
				const bool Inactive = ViewSwitchInactive(Data.m_SwitchNumber);
				bool IsEntBlink = false;
				int EntStartTick = -1;
				if(Data.m_Type == LASERTYPE_FREEZE)
				{
					IsEntBlink = ViewBlinkingLight;
					EntStartTick = ViewDraggerStartTick;
				}
				else if(Data.m_Type == LASERTYPE_GUN)
				{
					IsEntBlink = ViewBlinkingGun;
					EntStartTick = ViewGunStartTick;
				}
				else if(Data.m_Type == LASERTYPE_DRAGGER)
				{
					IsEntBlink = ViewBlinkingDragger;
					EntStartTick = ViewDraggerStartTick;
				}
				else if(Data.m_Type == LASERTYPE_DOOR)
				{
					if(Data.m_Predict && Inactive)
					{
						Data.m_From.x = Data.m_To.x;
						Data.m_From.y = Data.m_To.y;
					}
					EntStartTick = Tick;
				}
				else
				{
					IsEntBlink = ViewBlinkingDragger;
					EntStartTick = Tick;
				}
				if(Data.m_Predict && Inactive && IsEntBlink)
					continue;
				if(Data.m_StartTick <= 0 && EntStartTick != -1)
					Data.m_StartTick = EntStartTick;
				RenderLaser(&Data, false, 1.0f, Tick);
			}
			else if(const auto *pPickup = std::get_if<CPickupData>(&Item.m_Data))
			{
				if(ViewSwitchInactive(pPickup->m_SwitchNumber) && ViewBlinkingPickup)
					continue;
				CNetObj_Pickup Pickup{};
				if(ScreenRectPickup.Inside(pPickup->m_Pos) && pPickup->TryFillNetObj(Pickup))
					RenderPickup(&Pickup, &Pickup, false, pPickup->m_Flags, Tick);
			}
		}
		return;
	}

	if(UsePredicted && !ViewModeActive)
	{
		CGameWorld::CEntityIterator ProjectileIterator(&GameClient()->m_PrevPredictedWorld, CGameWorld::ENTTYPE_PROJECTILE);
		while(CProjectile *pProj = static_cast<CProjectile *>(ProjectileIterator.Next()))
		{
			if(!IsSuper && pProj->m_Number > 0 && pProj->m_Number < (int)aPlayableSwitchers.size() && !aPlayableSwitchers[pProj->m_Number].m_aStatus[PlayableSwitcherTeam] && (pProj->m_Explosive ? BlinkingProjEx : BlinkingProj))
				continue;

			CProjectileData Data = pProj->GetData();
			RenderProjectile(&Data, pProj->GetId(), ScreenRectProjectile);
		}
		CGameWorld::CEntityIterator LaserIterator(&GameClient()->m_PrevPredictedWorld, CGameWorld::ENTTYPE_LASER);
		while(CEntity *pEnt = LaserIterator.Next())
		{
			auto *const pLaser = dynamic_cast<CLaser *>(pEnt);
			if(!pLaser || pLaser->GetOwner() < 0 || !GameClient()->m_aClients[pLaser->GetOwner()].m_IsPredictedLocal)
				continue;
			CLaserData Data = pLaser->GetData();
			if(!IsLaserInside(Data))
				continue;
			RenderLaser(&Data, true);
		}
		if(!PracticeBranchWorld)
		{
			CGameWorld::CEntityIterator PickupIterator(&GameClient()->m_PrevPredictedWorld, CGameWorld::ENTTYPE_PICKUP);
			while(CPickup *pPickup = static_cast<CPickup *>(PickupIterator.Next()))
			{
				if(!IsSuper && pPickup->m_Layer == LAYER_SWITCH && pPickup->m_Number > 0 && pPickup->m_Number < (int)aPlayableSwitchers.size() && !aPlayableSwitchers[pPickup->m_Number].m_aStatus[PlayableSwitcherTeam] && BlinkingPickup)
					continue;

				if(pPickup->InDDNetTile())
				{
					if(auto *pPrev = (CPickup *)GameClient()->m_PrevPredictedWorld.GetEntity(pPickup->GetId(), CGameWorld::ENTTYPE_PICKUP))
					{
						CNetObj_Pickup Data, Prev;
						if(!pPickup->FillInfo(&Data) || !pPrev->FillInfo(&Prev))
							continue;
						RenderPickup(&Prev, &Data, true, pPickup->Flags());
					}
				}
			}
		}
	}

	// 旁观时 Predict() 为假，预测世界不属于练习分支；这里直接遍历分支世界
	// 补画抛射物与参与者发射的激光，否则 Q 之后练习里的散弹会突然消失。
	if(PracticeBranchWorld && !UsePredicted)
	{
		if(CGameWorld *pPracticeWorld = GameClient()->m_FastPractice.PracticeLightWorld())
		{
			std::vector<SSwitchers> *pPracticeSwitchers = GameClient()->m_FastPractice.PracticeSwitchers();
			const int PracticeTeam = GameClient()->m_FastPractice.PracticeSwitchTeam() >= 0 ?
							 GameClient()->m_FastPractice.PracticeSwitchTeam() :
							 PlayableSwitcherTeam;
			const std::vector<SSwitchers> &SwitcherStates = pPracticeSwitchers ? *pPracticeSwitchers : aPlayableSwitchers;
			CGameWorld::CEntityIterator ProjectileIterator(pPracticeWorld, CGameWorld::ENTTYPE_PROJECTILE);
			while(CProjectile *pProj = static_cast<CProjectile *>(ProjectileIterator.Next()))
			{
				if(!IsSuper && pProj->m_Number > 0 && pProj->m_Number < (int)SwitcherStates.size() && !SwitcherStates[pProj->m_Number].m_aStatus[PracticeTeam] && (pProj->m_Explosive ? BlinkingProjEx : BlinkingProj))
					continue;

				CProjectileData Data = pProj->GetData();
				RenderProjectile(&Data, pProj->GetId(), ScreenRectProjectile);
			}
			CGameWorld::CEntityIterator LaserIterator(pPracticeWorld, CGameWorld::ENTTYPE_LASER);
			while(CEntity *pEnt = LaserIterator.Next())
			{
				auto *pLaser = dynamic_cast<CLaser *>(pEnt);
				if(pLaser == nullptr)
					continue;
				CLaserData Data = pLaser->GetData();
				if(!IsLaserInside(Data))
					continue;
				RenderLaser(&Data, true);
			}
		}
	}

	if(PracticeBranchWorld)
	{
		if(CGameWorld *pPracticeWorld = GameClient()->m_FastPractice.PracticeLightWorld())
		{
			std::vector<SSwitchers> *pPracticeSwitchers = GameClient()->m_FastPractice.PracticeSwitchers();
			const int PracticeTeam = GameClient()->m_FastPractice.PracticeSwitchTeam() >= 0 ?
							 GameClient()->m_FastPractice.PracticeSwitchTeam() :
							 PlayableSwitcherTeam;
			const std::vector<SSwitchers> &SwitcherStates = pPracticeSwitchers ? *pPracticeSwitchers : aPlayableSwitchers;
			CGameWorld::CEntityIterator PickupIterator(pPracticeWorld, CGameWorld::ENTTYPE_PICKUP);
			while(CEntity *pEnt = PickupIterator.Next())
			{
				auto *pPickup = (CPickup *)pEnt;
				if(!IsSuper && pPickup->m_Layer == LAYER_SWITCH && pPickup->m_Number > 0 && pPickup->m_Number < (int)SwitcherStates.size() && !SwitcherStates[pPickup->m_Number].m_aStatus[PracticeTeam] && BlinkingPickup)
					continue;

				CNetObj_Pickup Data{};
				if(!pPickup->FillInfo(&Data))
					continue;
				if(!ScreenRectPickup.Inside(vec2(Data.m_X, Data.m_Y)))
					continue;
				RenderPickup(&Data, &Data, true, pPickup->Flags());
			}
		}
	}

	// 练习分支重建的静态激光没有对应的服务器快照，必须由分支世界自己绘制，
	// 否则走出网络裁剪范围后会出现看不见、却仍在冻结的机关。
	std::vector<vec2> vPracticeLightHubs;
	std::vector<vec2> vPracticeDoorHubs;
	std::vector<vec2> vPracticeDraggerHubs;
	// 机制视觉跟分支世界走，而不是跟预测开关走：旁观或服务器暂停时 Predict()
	// 为假，但分支仍在推进碰撞，少画一束激光就会出现“看不见却被冻住”。
	if(!RenderingMini)
	{
		const auto DrawMechanismWorld = [&](CGameWorld *pWorld, bool IsViewWorld, int Team) {
			if(pWorld == nullptr)
				return;
			const int ViewTick = IsViewWorld ? GameClient()->m_Ghost.ManualPlaybackTick() : -1;
			// 查看模式已隐藏主世界快照物件，回放机关按完整不透明度绘制，
			// 不再需要半透明叠加来和实时世界区分。
			const float Alpha = 1.0f;
			vPracticeLightHubs.reserve(64);
			vPracticeDoorHubs.reserve(64);
			vPracticeDraggerHubs.reserve(64);
			CGameWorld::CEntityIterator LightIterator(pWorld, CGameWorld::ENTTYPE_LIGHT);
			while(CEntity *pEnt = LightIterator.Next())
			{
				auto *pLight = dynamic_cast<CPracticeLight *>(pEnt);
				if(pLight == nullptr)
					continue;
				// 查看世界是半透明叠加，不能登记到主世界/练习机关的去重表；
				// 否则回放中关闭的机关会把仍在碰撞的实时机关一并从画面压掉。
				if(!IsViewWorld)
					vPracticeLightHubs.push_back(pLight->m_Pos);
				const std::optional<CLaserData> Data = pLight->RenderData(Team);
				if(!Data.has_value() || !IsLaserInside(*Data))
					continue;
				RenderLaser(&*Data, true, Alpha, ViewTick);
			}
			CGameWorld::CEntityIterator DoorIterator(pWorld, CGameWorld::ENTTYPE_DOOR);
			while(CEntity *pEnt = DoorIterator.Next())
			{
				auto *pDoor = dynamic_cast<CDoor *>(pEnt);
				if(pDoor == nullptr)
					continue;
				if(!IsViewWorld)
					vPracticeDoorHubs.push_back(pDoor->m_Pos);
				const CLaserData Data = pDoor->RenderData(Team);
				if(!IsLaserInside(Data))
					continue;
				RenderLaser(&Data, true, Alpha, ViewTick);
			}
			CGameWorld::CEntityIterator DraggerIterator(pWorld, CGameWorld::ENTTYPE_DRAGGER);
			while(CEntity *pEnt = DraggerIterator.Next())
			{
				auto *pDragger = dynamic_cast<CDragger *>(pEnt);
				if(pDragger == nullptr)
					continue;
				if(!IsViewWorld)
					vPracticeDraggerHubs.push_back(pDragger->m_Pos);
				std::optional<CLaserData> Data = pDragger->RenderData(Team);
				if(!Data.has_value() || !IsLaserInside(*Data))
					continue;
				if(IsViewWorld && Data->m_To == Data->m_From)
				{
					vec2 Target;
					if(GameClient()->m_RankGhost.ViewDraggerTarget(Data->m_From, &Target, (Data->m_Subtype & 1) != 0))
						Data->m_To = Target;
				}
				RenderLaser(&*Data, true, Alpha, ViewTick);
			}
			if(!IsViewWorld)
			{
				CGameWorld::CEntityIterator PlasmaIterator(pWorld, CGameWorld::ENTTYPE_PLASMA);
				while(CEntity *pEnt = PlasmaIterator.Next())
				{
					auto *pPlasma = dynamic_cast<CPlasma *>(pEnt);
					if(pPlasma == nullptr)
						continue;
					const CLaserData Data = pPlasma->RenderData();
					if(IsLaserInside(Data))
						RenderLaser(&Data, true, Alpha, ViewTick);
				}
			}
			// 影子机关炮只存在于查看模式；等离子球按回放播放头推进，不进入主世界物理。
			if(IsViewWorld)
			{
				for(const qm_shadow_gun::SPlasma &Plasma : GameClient()->m_RankGhost.ViewPlasmas())
				{
					CLaserData Data = {};
					Data.m_From = Plasma.m_Pos;
					Data.m_To = Plasma.m_Pos;
					Data.m_StartTick = pWorld->GameTick();
					Data.m_ExtraInfo = true;
					Data.m_Owner = -1;
					Data.m_Type = LASERTYPE_PLASMA;
					Data.m_SwitchNumber = Plasma.m_SwitchNumber;
					Data.m_Subtype = Plasma.m_Subtype;
					Data.m_Predict = false;
					if(IsLaserInside(Data))
						RenderLaser(&Data, true, Alpha, ViewTick);
				}
			}
		};

		// 查看模式与练习分支可能同时存在：影子机关半透明叠加，但绝不能因为
		// 打开回放就把正在游玩的练习机关从画面里挤掉。
		if(CGameWorld *pViewWorld = GameClient()->m_RankGhost.ViewMechanismWorld())
		{
			const int ViewTeam = GameClient()->m_RankGhost.ViewSwitchTeam() >= 0 ?
						     GameClient()->m_RankGhost.ViewSwitchTeam() :
						     PlayableSwitcherTeam;
			DrawMechanismWorld(pViewWorld, true, ViewTeam);
		}
		if(CGameWorld *pPracticeWorld = GameClient()->m_FastPractice.PracticeLightWorld())
		{
			const int PracticeTeam = GameClient()->m_FastPractice.PracticeSwitchTeam() >= 0 ?
							 GameClient()->m_FastPractice.PracticeSwitchTeam() :
							 PlayableSwitcherTeam;
			DrawMechanismWorld(pPracticeWorld, false, PracticeTeam);
		}
	}

	// showall 下同一帧可能包含数百个投射物。仅给当前绘制的世界建索引，
	// 不跨预测、分身或小窗复用实体指针。少量物件仍走原有的线性查找。
	auto &World = GameClient()->m_GameWorld;
	const auto &vEntities = GameClient()->SnapEntities();
	const CGameWorld::CProjectileIndex Projectiles(World, UsePredicted && !PracticeBranchWorld && !ViewModeActive ? vEntities.size() : 0);

	if(!ViewModeActive)
	{
		for(const CSnapEntities &Ent : vEntities)
		{
			const IClient::CSnapItem Item = Ent.m_Item;
			const void *pData = Item.m_pData;
			const CNetObj_EntityEx *pEntEx = Ent.m_pDataEx;

			if(Item.m_Type == NETOBJTYPE_PROJECTILE || Item.m_Type == NETOBJTYPE_DDRACEPROJECTILE || Item.m_Type == NETOBJTYPE_DDNETPROJECTILE)
			{
				// 练习分支的抛射物由分支世界唯一绘制，快照抛射物属于主世界。
				if(PracticeBranchWorld)
					continue;
				CProjectileData Data = ExtractProjectileInfo(Item.m_Type, pData, &GameClient()->m_GameWorld, pEntEx);
				if(!Data.HasValidStart())
					continue;
				bool Inactive = !IsSuper && Data.m_SwitchNumber > 0 && Data.m_SwitchNumber < (int)aPlayableSwitchers.size() && !aPlayableSwitchers[Data.m_SwitchNumber].m_aStatus[PlayableSwitcherTeam];
				if(Inactive && (Data.m_Explosive ? BlinkingProjEx : BlinkingProj))
					continue;
				if(UsePredicted)
				{
					if(auto *pProj = static_cast<CProjectile *>(World.FindMatch(Item.m_Id, Item.m_Type, pData, &Projectiles)))
					{
						bool IsOtherTeam = GameClient()->IsOtherTeam(pProj->GetOwner());
						if(pProj->m_LastRenderTick <= 0 && (pProj->m_Type != WEAPON_SHOTGUN || (!pProj->m_Freeze && !pProj->m_Explosive)) // skip ddrace shotgun bullets
							&& (pProj->m_Type == WEAPON_SHOTGUN || absolute(length(pProj->m_Direction) - 1.f) < 0.02f) // workaround to skip grenades on ball mod
							&& (pProj->GetOwner() < 0 || !GameClient()->m_aClients[pProj->GetOwner()].m_IsPredictedLocal || IsOtherTeam) // skip locally predicted projectiles
							&& !Client()->SnapFindItem(IClient::SNAP_PREV, Item.m_Type, Item.m_Id))
						{
							ReconstructSmokeTrail(&Data, pProj->m_DestroyTick);
						}
						pProj->m_LastRenderTick = Client()->GameTick(g_Config.m_ClDummy);
						if(!IsOtherTeam)
							continue;
					}
				}
				RenderProjectile(&Data, Item.m_Id, ScreenRectProjectile);
			}
			else if(Item.m_Type == NETOBJTYPE_PICKUP || Item.m_Type == NETOBJTYPE_DDNETPICKUP)
			{
				if(PracticeBranchWorld)
					continue;
				CPickupData Data = ExtractPickupInfo(Item.m_Type, pData, pEntEx);
				if(!Data.HasValidPosition())
					continue;
				bool Inactive = !IsSuper && Data.m_SwitchNumber > 0 && Data.m_SwitchNumber < (int)aPlayableSwitchers.size() && !aPlayableSwitchers[Data.m_SwitchNumber].m_aStatus[PlayableSwitcherTeam];

				if(Inactive && BlinkingPickup)
					continue;
				if(!ScreenRectPickup.Inside(Data.m_Pos))
					continue;
				if(UsePredicted)
				{
					auto *pPickup = (CPickup *)GameClient()->m_GameWorld.FindMatch(Item.m_Id, Item.m_Type, pData);
					if(pPickup && pPickup->InDDNetTile())
						continue;
				}
				const void *pPrev = Client()->SnapFindItem(IClient::SNAP_PREV, Item.m_Type, Item.m_Id);
				if(pPrev)
					RenderPickup((const CNetObj_Pickup *)pPrev, (const CNetObj_Pickup *)pData, false, Data.m_Flags);
			}
			else if(Item.m_Type == NETOBJTYPE_LASER || Item.m_Type == NETOBJTYPE_DDNETLASER)
			{
				// 主世界玩家发射的激光不能漏进分支画面。
				if(PracticeBranchWorld)
					continue;
				CLaserData Data = ExtractLaserInfo(Item.m_Type, pData, &World, pEntEx);
				if(!IsLaserInside(Data))
					continue;
				if(UsePredicted)
				{
					auto *pLaser = dynamic_cast<CLaser *>(World.FindMatch(Item.m_Id, Item.m_Type, pData));
					if(pLaser && pLaser->GetOwner() >= 0 && GameClient()->m_aClients[pLaser->GetOwner()].m_IsPredictedLocal)
						continue;
				}
				bool Inactive = !IsSuper && Data.m_SwitchNumber > 0 && Data.m_SwitchNumber < (int)aPlayableSwitchers.size() && !aPlayableSwitchers[Data.m_SwitchNumber].m_aStatus[PlayableSwitcherTeam];

				bool IsEntBlink = false;
				int EntStartTick = -1;
				if(Data.m_Type == LASERTYPE_FREEZE)
				{
					IsEntBlink = BlinkingLight;
					EntStartTick = DraggerStartTick;
				}
				else if(Data.m_Type == LASERTYPE_GUN)
				{
					IsEntBlink = BlinkingGun;
					EntStartTick = GunStartTick;
				}
				else if(Data.m_Type == LASERTYPE_DRAGGER)
				{
					IsEntBlink = BlinkingDragger;
					EntStartTick = DraggerStartTick;
				}
				else if(Data.m_Type == LASERTYPE_DOOR)
				{
					if(Data.m_Predict && (Inactive || IsSuper))
					{
						Data.m_From.x = Data.m_To.x;
						Data.m_From.y = Data.m_To.y;
					}
					EntStartTick = Client()->GameTick(g_Config.m_ClDummy);
				}
				else
				{
					IsEntBlink = BlinkingDragger;
					EntStartTick = Client()->GameTick(g_Config.m_ClDummy);
				}

				if(Data.m_Predict && Inactive && IsEntBlink)
				{
					continue;
				}

				if(Data.m_StartTick <= 0 && EntStartTick != -1)
				{
					Data.m_StartTick = EntStartTick;
				}

				// 同一束静态激光已经由分支世界绘制，跳过快照副本避免双重曝光与相位错位。
				bool PracticeDuplicate = false;
				if(Data.m_Type == LASERTYPE_FREEZE && Data.m_Owner < 0)
				{
					for(const vec2 &Hub : vPracticeLightHubs)
					{
						if(QmPracticeLaserHubMatches(Data.m_To, Hub))
						{
							PracticeDuplicate = true;
							break;
						}
					}
				}
				else if(Data.m_Type == LASERTYPE_DOOR && Data.m_Owner < 0)
				{
					for(const vec2 &Hub : vPracticeDoorHubs)
					{
						if(QmPracticeLaserHubMatches(Data.m_To, Hub))
						{
							PracticeDuplicate = true;
							break;
						}
					}
				}
				else if(Data.m_Type == LASERTYPE_DRAGGER)
				{
					for(const vec2 &Hub : vPracticeDraggerHubs)
					{
						if(QmPracticeLaserHubMatches(Data.m_From, Hub))
						{
							PracticeDuplicate = true;
							break;
						}
					}
				}
				if(PracticeDuplicate)
					continue;

				RenderLaser(&Data);
			}
		}
	}

	if(!ViewModeActive)
		RenderFlags();

	Graphics()->QuadsSetRotation(0);
	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);
}

void CItems::OnInit()
{
	Graphics()->QuadsSetRotation(0);
	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);

	m_ItemsQuadContainerIndex = Graphics()->CreateQuadContainer(false);

	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	m_RedFlagOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, -21.f, -42.f, 42.f, 84.f);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	m_BlueFlagOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, -21.f, -42.f, 42.f, 84.f);

	float ScaleX, ScaleY;
	Graphics()->GetSpriteScale(SPRITE_PICKUP_HEALTH, ScaleX, ScaleY);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	m_PickupHealthOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 64.f * ScaleX, 64.f * ScaleY);
	Graphics()->GetSpriteScale(SPRITE_PICKUP_ARMOR, ScaleX, ScaleY);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	m_PickupArmorOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 64.f * ScaleX, 64.f * ScaleY);
	Graphics()->GetSpriteScale(SPRITE_PICKUP_FREEZE, ScaleX, ScaleY);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	m_PickupFreezeOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 64.f * ScaleX, 64.f * ScaleY);

	for(int i = 0; i < NUM_WEAPONS; ++i)
	{
		Graphics()->GetSpriteScale(g_pData->m_Weapons.m_aId[i].m_pSpriteBody, ScaleX, ScaleY);
		Graphics()->QuadsSetSubset(0, 0, 1, 1);
		m_aPickupWeaponOffset[i] = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleX, g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleY);
	}
	Graphics()->GetSpriteScale(SPRITE_PICKUP_NINJA, ScaleX, ScaleY);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	m_PickupNinjaOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 128.f * ScaleX, 128.f * ScaleY);

	for(int i = 0; i < 4; i++)
	{
		Graphics()->GetSpriteScale(SPRITE_PICKUP_ARMOR_SHOTGUN + i, ScaleX, ScaleY);
		Graphics()->QuadsSetSubset(0, 0, 1, 1);
		m_aPickupWeaponArmorOffset[i] = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 64.f * ScaleX, 64.f * ScaleY);
	}

	for(int &ProjectileOffset : m_aProjectileOffset)
	{
		Graphics()->QuadsSetSubset(0, 0, 1, 1);
		ProjectileOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 32.f);
	}

	for(int &ParticleSplatOffset : m_aParticleSplatOffset)
	{
		Graphics()->QuadsSetSubset(0, 0, 1, 1);
		ParticleSplatOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 24.f);
	}

	Graphics()->GetSpriteScale(SPRITE_PART_PULLEY, ScaleX, ScaleY);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	m_PulleyHeadOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 20.f * ScaleX);

	Graphics()->GetSpriteScale(SPRITE_PART_HECTAGON, ScaleX, ScaleY);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	m_FreezeHeadOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 20.f * ScaleX);

	IGraphics::CQuadItem Brick(0, 0, 16.0f, 16.0f);
	m_DoorHeadOffset = Graphics()->QuadContainerAddQuads(m_ItemsQuadContainerIndex, &Brick, 1);

	Graphics()->QuadContainerUpload(m_ItemsQuadContainerIndex);
}

void CItems::ReconstructSmokeTrail(const CProjectileData *pCurrent, int DestroyTick)
{
	if(!pCurrent->HasValidStart())
		return;
	if(GameClient()->IsRenderingDummyMiniMap())
		return;

	bool LocalPlayerInGame = false;

	if(GameClient()->m_Snap.m_pLocalInfo)
		LocalPlayerInGame = GameClient()->m_aClients[GameClient()->m_Snap.m_pLocalInfo->m_ClientId].m_Team != TEAM_SPECTATORS;
	if(!GameClient()->AntiPingGunfire() || !LocalPlayerInGame)
		return;

	int PredictionTick = Client()->GetPredictionTick();
	const SQmFocusModeDecisions Focus = GetQmFocusModeDecisions();

	if(PredictionTick == pCurrent->m_StartTick)
		return;

	// get positions
	float Curvature = 0;
	float Speed = 0;
	const CTuningParams *pTuning = GameClient()->GetTuning(pCurrent->m_TuneZone);

	if(pCurrent->m_Type == WEAPON_GRENADE)
	{
		Curvature = pTuning->m_GrenadeCurvature;
		Speed = pTuning->m_GrenadeSpeed;
	}
	else if(pCurrent->m_Type == WEAPON_SHOTGUN)
	{
		Curvature = pTuning->m_ShotgunCurvature;
		Speed = pTuning->m_ShotgunSpeed;
	}
	else if(pCurrent->m_Type == WEAPON_GUN)
	{
		Curvature = pTuning->m_GunCurvature;
		Speed = pTuning->m_GunSpeed;
	}

	float Pt = (QmItemTickDelta(PredictionTick, pCurrent->m_StartTick) + Client()->PredIntraGameTick(g_Config.m_ClDummy)) / (float)Client()->GameTickSpeed();
	if(Pt < 0)
		return; // projectile haven't been shot yet

	float Gt = QmItemTickDelta(Client()->PrevGameTick(g_Config.m_ClDummy), pCurrent->m_StartTick) / (float)Client()->GameTickSpeed() + Client()->GameTickTime(g_Config.m_ClDummy);

	float Alpha = 1.f;
	if(pCurrent->m_ExtraInfo && pCurrent->m_Owner >= 0)
	{
		if(GameClient()->IsOtherTeam(pCurrent->m_Owner))
			Alpha = g_Config.m_ClShowOthersAlpha / 100.0f;
	}

	float T = Pt;
	if(DestroyTick >= 0)
		T = std::min(Pt, (QmItemTickDelta(DestroyTick, pCurrent->m_StartTick, -1) + Client()->PredIntraGameTick(g_Config.m_ClDummy)) / (float)Client()->GameTickSpeed());

	float MinTrailSpan = 0.4f * ((pCurrent->m_Type == WEAPON_GRENADE) ? 0.5f : 0.25f);
	float Step = std::max(Client()->FrameTimeAverage(), (pCurrent->m_Type == WEAPON_GRENADE) ? 0.02f : 0.01f);
	QmForEachItemTrailSample(QmItemTrailRange(Gt, T, Step), [&](int64_t Index) {
		float t = Step * static_cast<float>(Index) + 0.4f * Step * random_float(-0.5f, 0.5f);
		vec2 Pos = CalcPos(pCurrent->m_StartPos, pCurrent->m_StartVel, Curvature, Speed, t);
		vec2 PrevPos = CalcPos(pCurrent->m_StartPos, pCurrent->m_StartVel, Curvature, Speed, t - 0.001f);
		vec2 Vel = Pos - PrevPos;
		float TimePassed = Pt - t;
		if(Pt - MinTrailSpan > 0.01f)
			TimePassed = std::min(TimePassed, (TimePassed - MinTrailSpan) / (Pt - MinTrailSpan) * (MinTrailSpan * 0.5f) + MinTrailSpan);
		// add particle for this projectile
		if(pCurrent->m_Type == WEAPON_GRENADE && !Focus.m_HideExplosionEffects)
			return GameClient()->m_Effects.SmokeTrail(Pos, Vel * -1, Alpha, TimePassed);
		return GameClient()->m_Effects.BulletTrail(Pos, Alpha, TimePassed);
	});
}
