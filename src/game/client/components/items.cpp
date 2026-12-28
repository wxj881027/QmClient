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
#include <game/client/prediction/practice_guns.h>
#include <game/client/projectile_data.h>
#include <game/mapitems.h>

#include <array>
#include <cmath>

// 每个视图按遍历顺序收集连续的子弹和拾取物。只延后图形提交，
// 烟迹、闪光和动画时钟仍在遍历到该实体时更新。
class CItems::CSpriteBatch
{
	IGraphics &m_Graphics;
	const int m_Container;
	std::array<IGraphics::SSpriteLayer, 32> m_aLayers;
	size_t m_Count = 0;
	bool m_ResetRotation = false;

public:
	CSpriteBatch(IGraphics &Graphics, int Container) :
		m_Graphics(Graphics), m_Container(Container) {}

	void Add(const IGraphics::SSpriteLayer &Layer, bool ResetRotation)
	{
		m_aLayers[m_Count++] = Layer;
		m_ResetRotation = ResetRotation;
		if(m_Count == m_aLayers.size())
			Flush();
	}

	void Flush()
	{
		if(m_Count == 0)
			return;
		m_Graphics.RenderSpriteLayers(m_Container, {m_aLayers.data(), m_Count});
		if(m_ResetRotation)
			m_Graphics.QuadsSetRotation(0);
		m_Count = 0;
	}
};

void CItems::RenderProjectile(CSpriteBatch &Sprites, const CProjectileData *pCurrent, int ItemId, const CScreenRect &ScreenRect, int ViewTick)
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

	float Rotation = 0.f;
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
		Rotation = (ViewTick >= 0 ? Ct : s_Time) * pi * 2 * 2 + ItemId;
	}
	else
	{
		if(AllowEffects)
			GameClient()->m_Effects.BulletTrail(Pos, Alpha, 0.0f);

		if(length(Vel) > 0.00001f)
			Rotation = angle(Vel);
	}

	const auto Texture = GameClient()->m_GameSkin.m_aSpriteWeaponProjectiles[CurWeapon];
	if(Texture.IsValid())
		Sprites.Add({Texture, m_ProjectileOffset, Pos, vec2(1.f, 1.f), ColorRGBA(1.f, 1.f, 1.f, Alpha), Rotation}, false);
	else
	{
		// 模组可以发射没有贴图的弹丸，仍保留原来的旋转状态。
		Sprites.Flush();
		Graphics()->QuadsSetRotation(Rotation);
	}
}

void CItems::RenderPickup(CSpriteBatch &Sprites, const CNetObj_Pickup *pPrev, const CNetObj_Pickup *pCurrent, bool IsPredicted, int Flags, int ViewTick)
{
	if(!QmCollision::CanRoundPosition(vec2(pPrev->m_X, pPrev->m_Y)) || !QmCollision::CanRoundPosition(vec2(pCurrent->m_X, pCurrent->m_Y)))
		return;
	int CurWeapon = std::clamp(pCurrent->m_Subtype, 0, NUM_WEAPONS - 1);
	const bool AllowEffects = ViewTick < 0 && !GameClient()->IsRenderingDummyMiniMap();
	IGraphics::CTextureHandle Texture;
	int QuadOffset;
	float IntraTick = IsPredicted ? Client()->PredIntraGameTick(g_Config.m_ClDummy) : Client()->IntraGameTick(g_Config.m_ClDummy);
	vec2 Pos = mix(vec2(pPrev->m_X, pPrev->m_Y), vec2(pCurrent->m_X, pCurrent->m_Y), IntraTick);
	if(pCurrent->m_Type == POWERUP_HEALTH)
	{
		QuadOffset = m_PickupHealthOffset;
		Texture = GameClient()->m_GameSkin.m_SpritePickupHealth;
	}
	else if(pCurrent->m_Type == POWERUP_FREEZE)
	{
		QuadOffset = m_PickupFreezeOffset;
		Texture = GameClient()->m_GameSkin.m_SpritePickupFreeze;
	}
	else if(pCurrent->m_Type == POWERUP_ARMOR)
	{
		QuadOffset = m_PickupArmorOffset;
		Texture = GameClient()->m_GameSkin.m_SpritePickupArmor;
	}
	else if(pCurrent->m_Type == POWERUP_WEAPON)
	{
		QuadOffset = m_aPickupWeaponOffset[CurWeapon];
		Texture = GameClient()->m_GameSkin.m_aSpritePickupWeapons[CurWeapon];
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

		Texture = GameClient()->m_GameSkin.m_SpritePickupNinja;
	}
	else if(pCurrent->m_Type >= POWERUP_ARMOR_SHOTGUN && pCurrent->m_Type <= POWERUP_ARMOR_LASER)
	{
		QuadOffset = m_aPickupWeaponArmorOffset[pCurrent->m_Type - POWERUP_ARMOR_SHOTGUN];
		Texture = GameClient()->m_GameSkin.m_aSpritePickupWeaponArmor[pCurrent->m_Type - POWERUP_ARMOR_SHOTGUN];
	}
	else
	{
		return;
	}
	float Rotation = 0.f;
	vec2 Scale = vec2(1, 1);
	if(Flags & PICKUPFLAG_XFLIP)
		Scale.x = -Scale.x;

	if(Flags & PICKUPFLAG_YFLIP)
		Scale.y = -Scale.y;

	if(Flags & PICKUPFLAG_ROTATE)
	{
		Rotation = 90.f * (pi / 180);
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

	Sprites.Add({Texture, QuadOffset, Pos, Scale, ColorRGBA(1.f, 1.f, 1.f, 1.f), Rotation}, true);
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
			Pos = GameClient()->Scene().Position(FlagCarrier);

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

void CItems::RenderLaser(CSpriteBatch &Sprites, const CLaserData *pCurrent, bool IsPredicted, float AlphaScale, int ViewTick)
{
	Sprites.Flush();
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
			const auto Trail = GameClient()->m_Glint.PrepareTrail(*Graphics(), qm_glint::EXTRAS, SPRITE_PART_PULLEY - SPRITE_PART_SNOWFLAKE,
				GameClient()->m_ExtrasSkin.m_SpritePulley);
			material::CBatch Batch(*Graphics());
			for(int Orb = 0; Orb < 3; ++Orb)
			{
				const float Phase = Orb * 120.0f + TicksHead;
				const vec2 Offset = rotate(vec2(10, 0), Phase);
				const vec2 Delta = Offset - rotate(vec2(10, 0), Phase - Turn);
				const qm_glint::SPose Pose{pCurrent->m_From + Offset, vec2(15 * X, 15 * X), TicksHead + Orb * pi * 2.0f / 3.0f, OuterColor.a};
				Trail.Draw(Batch, Pose, Delta, Turn, OuterColor.WithAlpha(1));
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

	const auto HeadLayer = [](IGraphics::CTextureHandle Texture, int QuadOffset, float X, float Y, float Scale, ColorRGBA Color, float Rotation) {
		return IGraphics::SSpriteLayer{Texture, QuadOffset, vec2(X, Y), vec2(Scale, Scale), Color, Rotation};
	};
	// 门挡在终点，牵引器在起点，冻结光束在终点叠加雪花。其余光束才画命中特效。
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
		const auto Texture = GameClient()->m_ExtrasSkin.m_SpritePulley;
		// 外层先全部铺完，再按相同顺序覆盖内层。两层共用轨道位置和转角。
		constexpr size_t OrbCount = 3;
		IGraphics::SSpriteLayer aLayers[2 * (OrbCount + 1)];
		const size_t LayerSize = OrbCount + (Len > 0.f ? 1 : 0);
		size_t Index = 0;
		if(Len > 0.f)
		{
			aLayers[Index] = HeadLayer(Texture, m_PulleyHeadOffset, From.x, From.y, 1.f, OuterColor, 0.f);
			aLayers[Index + LayerSize] = HeadLayer(Texture, m_PulleyHeadOffset, From.x, From.y, 4.f / 5.f, InnerColor, 0.f);
			++Index;
		}
		for(size_t Orb = 0; Orb < OrbCount; ++Orb, ++Index)
		{
			const vec2 Center = From + rotate(vec2(10.f, 0.f), Orb * 120.f + TicksHead);
			const float Rotation = TicksHead + Orb * pi * 2.f / 3.f;
			aLayers[Index] = HeadLayer(Texture, m_PulleyHeadOffset, Center.x, Center.y, 0.75f, OuterColor, Rotation);
			aLayers[Index + LayerSize] = HeadLayer(Texture, m_PulleyHeadOffset, Center.x, Center.y, 0.75f - 1.f / 5.f, InnerColor, Rotation);
		}
		if(g_Config.m_QmGlintExtrasEnabled)
		{
			// 直接复用外层精灵的轨道位置和旋转，整批光晕先于滑轮本体提交。
			float X, Y;
			Graphics()->GetSpriteScale(SPRITE_PART_PULLEY, X, Y);
			const vec2 Size(20 * X, 20 * X);
			const auto Shell = GameClient()->m_Glint.PrepareShell(*Graphics(), qm_glint::EXTRAS, SPRITE_PART_PULLEY - SPRITE_PART_SNOWFLAKE, Client()->GlobalTime());
			material::CBatch Batch(*Graphics());
			for(size_t i = 0; i < LayerSize; ++i)
			{
				const auto &Layer = aLayers[i];
				Shell.Draw(Batch, {Layer.m_Position, Size * Layer.m_Scale, Layer.m_Rotation, OuterColor.a});
			}
		}
		Graphics()->RenderSpriteLayers(m_ItemsQuadContainerIndex, {aLayers, LayerSize * 2});
	}
	else if(Type == LASERTYPE_FREEZE)
	{
		const float Pulsation = qm_laser::FreezePulsation(TicksHead);
		const float Angle = angle(Pos - From);
		const IGraphics::SSpriteLayer aLayers[] = {
			HeadLayer(GameClient()->m_ExtrasSkin.m_SpriteHectagon, m_FreezeHeadOffset, Pos.x, Pos.y, 6.f / 5.f * Pulsation, OuterColor, Angle),
			HeadLayer(GameClient()->m_ExtrasSkin.m_SpriteParticleSnowflake, m_FreezeHeadOffset, Pos.x, Pos.y, Pulsation, CoreColor, Angle)};
		if(g_Config.m_QmGlintExtrasEnabled)
		{
			// 六边形和雪花各有一层光晕，雪花光晕必须覆盖六边形本体。
			float X, Y;
			Graphics()->GetSpriteScale(SPRITE_PART_HECTAGON, X, Y);
			const vec2 Size = vec2(20 * X, 20 * X) * Pulsation;
			GameClient()->m_Glint.Draw(*Graphics(), qm_glint::EXTRAS, SPRITE_PART_HECTAGON - SPRITE_PART_SNOWFLAKE,
				{Pos, Size * (6.0f / 5.0f), Angle, OuterColor.a}, Client()->GlobalTime());
			Graphics()->RenderSpriteLayers(m_ItemsQuadContainerIndex, {aLayers, 1});
			GameClient()->m_Glint.Draw(*Graphics(), qm_glint::EXTRAS, 0,
				{Pos, Size, Angle, CoreColor.a}, Client()->GlobalTime());
			Graphics()->RenderSpriteLayers(m_ItemsQuadContainerIndex, {aLayers + 1, 1});
		}
		else
			Graphics()->RenderSpriteLayers(m_ItemsQuadContainerIndex, aLayers);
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

		const auto DrawImpact = [&](float OuterScale, ColorRGBA Halo, float InnerScale, ColorRGBA Core) {
			const auto Texture = GameClient()->m_ParticlesSkin.m_aSpriteParticleSplat[CurParticle];
			const int QuadOffset = m_aParticleSplatOffset[CurParticle];
			const IGraphics::SSpriteLayer aLayers[] = {
				HeadLayer(Texture, QuadOffset, Pos.x, Pos.y, OuterScale, Halo, SplatFrame.m_Rotation),
				HeadLayer(Texture, QuadOffset, Pos.x, Pos.y, InnerScale, Core, SplatFrame.m_Rotation)};
			Graphics()->RenderSpriteLayers(m_ItemsQuadContainerIndex, aLayers);
		};
		if(Optics)
		{
			qm_laser::DrawLaserPass(*Graphics(), *Optics, qm_laser::EPass::ADDITIVE);
			const float Opacity = Optics->m_Settings.m_Opacity;
			if(Opacity > 0.f)
			{
				DrawImpact((22.f / 24.f) * Optics->m_ImpactScale, Optics->m_Palette.m_Halo.WithMultipliedAlpha(0.42f * Opacity),
					(15.f / 24.f) * Optics->m_ImpactScale, Optics->m_Palette.m_HotCore.WithMultipliedAlpha(0.86f * Opacity));
			}
		}
		else
			DrawImpact(1.f, OuterColor, 20.f / 24.f, InnerColor);
	}

	if(Optics && (Type == LASERTYPE_DOOR || Type == LASERTYPE_DRAGGER || Type == LASERTYPE_FREEZE))
		qm_laser::DrawLaserPass(*Graphics(), *Optics, qm_laser::EPass::ADDITIVE);
	Graphics()->BlendNormal();
	Graphics()->QuadsSetRotation(0.0f);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
}

void CItems::OnRender()
{
	RenderView(Graphics()->GetScreen());
}

void CItems::RenderView(const CScreenRect &ScreenRect)
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	const bool RenderingMini = GameClient()->IsRenderingDummyMiniMap();
	auto *pPracticeWorld = RenderingMini ? nullptr : GameClient()->m_FastPractice.PracticeLightWorld();
	const auto Sources = SItemViewSources::Resolve(RenderingMini, !RenderingMini && GameClient()->m_RankGhost.HasRecordedWorld(),
		pPracticeWorld != nullptr, !RenderingMini && GameClient()->Predict() && GameClient()->AntiPingGunfire());
	const bool UsePredicted = Sources.m_Shots == EItemWorld::PREDICTED;
	const bool IsSuper = GameClient()->IsLocalCharSuper();
	const int Tick = Client()->GameTick(g_Config.m_ClDummy);
	const auto Phase = SQmItemPhase::Resolve(Tick, Client()->GameTickSpeed());
	const int PlayableSwitcherTeam = GameClient()->SwitchStateTeam();
	const int DraggerStartTick = std::max(Phase.m_GunStartTick, Tick - 4);
	const auto &aPlayableSwitchers = GameClient()->PlayableSwitchers();
	const auto InactiveSwitch = [&](int Number) {
		return !IsSuper && Number > 0 && static_cast<size_t>(Number) < aPlayableSwitchers.size() && !aPlayableSwitchers[Number].m_aStatus[PlayableSwitcherTeam];
	};

	CScreenRect ScreenRectLaser = ScreenRect;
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

	CSpriteBatch Sprites(*Graphics(), m_ItemsQuadContainerIndex);
	if(Sources.m_Recorded)
	{
		const int Tick = GameClient()->m_Ghost.ManualTimeline().ToAbsolute(GameClient()->m_Ghost.ManualPlaybackTick());
		for(const auto &Item : GameClient()->m_RankGhost.ViewRecordedItems(Tick))
		{
			if(const auto *pProjectile = std::get_if<CProjectileData>(&Item.m_Data))
				RenderProjectile(Sprites, pProjectile, Item.m_Id, ScreenRectProjectile, Tick);
			else if(const auto *pLaser = std::get_if<CLaserData>(&Item.m_Data))
			{
				if(IsLaserInside(*pLaser))
					RenderLaser(Sprites, pLaser, false, 1.0f, Tick);
			}
			else if(const auto *pPickup = std::get_if<CPickupData>(&Item.m_Data))
			{
				CNetObj_Pickup Pickup{};
				if(ScreenRectPickup.Inside(pPickup->m_Pos) && pPickup->TryFillNetObj(Pickup))
					RenderPickup(Sprites, &Pickup, &Pickup, false, pPickup->m_Flags, Tick);
			}
		}
		Sprites.Flush();
		return;
	}

	// 预测读上一 tick 值帧，旁观停下时直接读练习分支。两种来源共用当前视图的开关与裁剪。
	const auto &Previous = GameClient()->m_PreviousPrediction;
	const auto DrawProjectile = [&](const CProjectileData &Data, int Id) {
		if(!InactiveSwitch(Data.m_SwitchNumber) || !(Data.m_Explosive ? Phase.m_BlinkingLight : Phase.m_BlinkingProj))
			RenderProjectile(Sprites, &Data, Id, ScreenRectProjectile);
	};
	const auto DrawLaser = [&](const CLaserData &Data) {
		if(UsePredicted && (Data.m_Owner < 0 || Data.m_Owner >= MAX_CLIENTS || !GameClient()->Scene().Character(Data.m_Owner).m_IsPredictedLocal))
			return;
		if(IsLaserInside(Data))
			RenderLaser(Sprites, &Data, true);
	};
	if(UsePredicted)
	{
		for(const auto &Projectile : Previous.Projectiles())
			DrawProjectile(Projectile.m_Data, Projectile.m_Id);
		for(const auto &Laser : Previous.Lasers())
			DrawLaser(Laser);
	}
	else if(Sources.m_Shots == EItemWorld::PRACTICE)
	{
		CGameWorld::CEntityIterator ProjectileIterator(pPracticeWorld, CGameWorld::ENTTYPE_PROJECTILE);
		while(auto *pProj = static_cast<CProjectile *>(ProjectileIterator.Next()))
			DrawProjectile(pProj->GetData(), pProj->GetId());
		CGameWorld::CEntityIterator LaserIterator(pPracticeWorld, CGameWorld::ENTTYPE_LASER);
		while(CEntity *pEnt = LaserIterator.Next())
			if(auto *pLaser = dynamic_cast<CLaser *>(pEnt))
				DrawLaser(pLaser->GetData());
	}

	if(Sources.m_Pickups == EItemWorld::PREDICTED)
	{
		for(const auto &Pickup : Previous.Pickups())
		{
			if(InactiveSwitch(Pickup.m_SwitchNumber) && Phase.m_BlinkingPickup)
				continue;
			RenderPickup(Sprites, &Pickup.m_Previous, &Pickup.m_Current, true, Pickup.m_Flags);
		}
	}
	else if(Sources.m_Pickups == EItemWorld::PRACTICE)
	{
		CGameWorld::CEntityIterator PickupIterator(pPracticeWorld, CGameWorld::ENTTYPE_PICKUP);
		while(auto *pPickup = static_cast<CPickup *>(PickupIterator.Next()))
		{
			if(pPickup->m_Layer == LAYER_SWITCH && InactiveSwitch(pPickup->m_Number) && Phase.m_BlinkingPickup)
				continue;
			CNetObj_Pickup Data{};
			if(pPickup->FillInfo(&Data) && ScreenRectPickup.Inside(vec2(Data.m_X, Data.m_Y)))
				RenderPickup(Sprites, &Data, &Data, true, pPickup->Flags());
		}
	}

	if(Sources.m_Shadow || pPracticeWorld)
	{
		const auto DrawMechanismWorld = [&](CGameWorld *pWorld, bool IsViewWorld, int Team) {
			if(pWorld == nullptr)
				return;
			const int ViewTick = IsViewWorld ? GameClient()->m_Ghost.ManualPlaybackTick() : -1;
			const float Alpha = IsViewWorld ? 0.55f : 1.0f;
			CGameWorld::CEntityIterator LightIterator(pWorld, CGameWorld::ENTTYPE_LIGHT);
			while(CEntity *pEnt = LightIterator.Next())
			{
				auto *pLight = dynamic_cast<CPracticeLight *>(pEnt);
				if(pLight == nullptr)
					continue;
				const std::optional<CLaserData> Data = pLight->RenderData(Team);
				if(!Data.has_value() || !IsLaserInside(*Data))
					continue;
				RenderLaser(Sprites, &*Data, true, Alpha, ViewTick);
			}
			CGameWorld::CEntityIterator DoorIterator(pWorld, CGameWorld::ENTTYPE_DOOR);
			while(CEntity *pEnt = DoorIterator.Next())
			{
				auto *pDoor = dynamic_cast<CDoor *>(pEnt);
				if(pDoor == nullptr)
					continue;
				const CLaserData Data = pDoor->RenderData(Team);
				if(!IsLaserInside(Data))
					continue;
				RenderLaser(Sprites, &Data, true, Alpha, ViewTick);
			}
			CGameWorld::CEntityIterator DraggerIterator(pWorld, CGameWorld::ENTTYPE_DRAGGER);
			while(CEntity *pEnt = DraggerIterator.Next())
			{
				auto *pDragger = dynamic_cast<CDragger *>(pEnt);
				if(pDragger == nullptr)
					continue;
				std::optional<CLaserData> Data = pDragger->RenderData(Team);
				if(!Data.has_value() || !IsLaserInside(*Data))
					continue;
				if(IsViewWorld && Data->m_To == Data->m_From)
				{
					vec2 Target;
					if(GameClient()->m_RankGhost.ViewDraggerTarget(Data->m_From, &Target, (Data->m_Subtype & 1) != 0))
						Data->m_To = Target;
				}
				RenderLaser(Sprites, &*Data, true, Alpha, ViewTick);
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
						RenderLaser(Sprites, &Data, true, Alpha, ViewTick);
				}

				// 炮弹后生成，位于服务端激光链首。发射器随后绘制，即使停止发射也保留炮位。
				const auto PracticePhase = SQmItemPhase::Resolve(pWorld->GameTick(), pWorld->GameTickSpeed());
				pWorld->m_PracticeGuns.ForEachVisible(ScreenRectLaser.m_TopLeft, ScreenRectLaser.m_BottomRight, [&](const CPracticeGuns::SView &Gun) {
					if(PracticePhase.m_BlinkingPickup && InactiveSwitch(Gun.m_Number))
						return;
					const CLaserData Data = Gun.RenderData(PracticePhase.m_GunStartTick);
					if(Data.HasValidPositions())
						RenderLaser(Sprites, &Data, true, Alpha, ViewTick);
				});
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
						RenderLaser(Sprites, &Data, true, Alpha, ViewTick);
				}
			}
		};

		// 查看模式与练习分支可能同时存在：影子机关半透明叠加，但绝不能因为
		// 打开回放就把正在游玩的练习机关从画面里挤掉。
		if(CGameWorld *pViewWorld = Sources.m_Shadow ? GameClient()->m_RankGhost.ViewMechanismWorld() : nullptr)
		{
			const int ViewTeam = GameClient()->m_RankGhost.ViewSwitchTeam();
			DrawMechanismWorld(pViewWorld, true, ViewTeam >= 0 ? ViewTeam : PlayableSwitcherTeam);
		}
		if(pPracticeWorld)
			DrawMechanismWorld(pPracticeWorld, false, PlayableSwitcherTeam);
	}

	// 练习分支独占机关来源，不再收集一份永远不会和快照同时使用的去重表。
	if(Sources.m_Snapshot)
	{
		auto &World = GameClient()->m_GameWorld;
		const auto &Objects = GameClient()->SnapshotObjects();
		for(const CSnapEntities &Ent : Objects.Ordered())
		{
			const auto &Item = Ent.m_Item;
			if(Ent.m_Kind == CSnapEntities::EKind::PROJECTILE)
			{
				const auto &Data = Objects.Projectiles()[Ent.m_DataIndex];
				if(!Data.HasValidStart())
					continue;
				const bool Inactive = InactiveSwitch(Data.m_SwitchNumber);
				if(Inactive && (Data.m_Explosive ? Phase.m_BlinkingLight : Phase.m_BlinkingProj))
					continue;
				if(UsePredicted)
				{
					if(auto *pProj = World.FindMatch(Item.m_Id, Data))
					{
						bool IsOtherTeam = GameClient()->IsOtherTeam(pProj->GetOwner());
						if(pProj->m_LastRenderTick <= 0 && (pProj->m_Type != WEAPON_SHOTGUN || (!pProj->m_Freeze && !pProj->m_Explosive)) // skip ddrace shotgun bullets
							&& (pProj->m_Type == WEAPON_SHOTGUN || absolute(length(pProj->m_Direction) - 1.f) < 0.02f) // workaround to skip grenades on ball mod
							&& (pProj->GetOwner() < 0 || !GameClient()->Scene().Character(pProj->GetOwner()).m_IsPredictedLocal || IsOtherTeam) // skip locally predicted projectiles
							&& !Ent.m_pPrevious)
						{
							ReconstructSmokeTrail(&Data, pProj->m_DestroyTick);
						}
						pProj->m_LastRenderTick = Tick;
						if(!IsOtherTeam)
							continue;
					}
				}
				RenderProjectile(Sprites, &Data, Item.m_Id, ScreenRectProjectile);
			}
			else if(Ent.m_Kind == CSnapEntities::EKind::PICKUP)
			{
				const auto &Data = Objects.Pickups()[Ent.m_DataIndex];
				if(!Data.HasValidPosition())
					continue;
				const bool Inactive = InactiveSwitch(Data.m_SwitchNumber);

				if(Inactive && Phase.m_BlinkingPickup)
					continue;
				if(!ScreenRectPickup.Inside(Data.m_Pos))
					continue;
				if(UsePredicted)
				{
					auto *pPickup = World.FindMatch(Item.m_Id, Data);
					if(pPickup && pPickup->InDDNetTile())
						continue;
				}
				if(Ent.m_pPrevious)
					RenderPickup(Sprites, static_cast<const CNetObj_Pickup *>(Ent.m_pPrevious), static_cast<const CNetObj_Pickup *>(Item.m_pData), false, Data.m_Flags);
			}
			else
			{
				CLaserData Data = Objects.Lasers()[Ent.m_DataIndex];
				if(!IsLaserInside(Data))
					continue;
				if(UsePredicted)
				{
					// 预测匹配沿用原始激光种类，机关扩展仅影响绘制和世界更新。
					const auto *pRaw = Item.m_Type == NETOBJTYPE_DDNETLASER ? static_cast<const CNetObj_DDNetLaser *>(Item.m_pData) : nullptr;
					const int RawType = pRaw ? pRaw->m_Type : -1;
					auto *pLaser = RawType == LASERTYPE_RIFLE || RawType == LASERTYPE_SHOTGUN ?
						static_cast<CLaser *>(World.GetEntity(Item.m_Id, CGameWorld::ENTTYPE_LASER)) : nullptr;
					if(pLaser && !pLaser->Match(Data))
						pLaser = nullptr;
					if(pLaser && pLaser->GetOwner() >= 0 && GameClient()->Scene().Character(pLaser->GetOwner()).m_IsPredictedLocal)
						continue;
				}
				const bool Inactive = InactiveSwitch(Data.m_SwitchNumber);

				bool IsEntBlink = false;
				int EntStartTick = -1;
				if(Data.m_Type == LASERTYPE_FREEZE)
				{
					IsEntBlink = Phase.m_BlinkingLight;
					EntStartTick = DraggerStartTick;
				}
				else if(Data.m_Type == LASERTYPE_GUN)
				{
					IsEntBlink = Phase.m_BlinkingPickup;
					EntStartTick = Phase.m_GunStartTick;
				}
				else if(Data.m_Type == LASERTYPE_DRAGGER)
				{
					IsEntBlink = Phase.m_BlinkingPickup;
					EntStartTick = DraggerStartTick;
				}
				else if(Data.m_Type == LASERTYPE_DOOR)
				{
					if(Data.m_Predict && (Inactive || IsSuper))
					{
						Data.m_From.x = Data.m_To.x;
						Data.m_From.y = Data.m_To.y;
					}
					EntStartTick = Tick;
				}
				else
				{
					IsEntBlink = Phase.m_BlinkingPickup;
					EntStartTick = Tick;
				}

				if(Data.m_Predict && Inactive && IsEntBlink)
				{
					continue;
				}

				if(Data.m_StartTick <= 0 && EntStartTick != -1)
				{
					Data.m_StartTick = EntStartTick;
				}

				RenderLaser(Sprites, &Data);
			}
		}
	}

	Sprites.Flush();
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
	m_BlueFlagOffset = m_RedFlagOffset;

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

	// 子弹和命中帧使用独立贴图，各自只需要一个全幅网格。
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	m_ProjectileOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 32.f);
	const int SplatOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 24.f);
	for(int &Offset : m_aParticleSplatOffset)
		Offset = SplatOffset;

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
