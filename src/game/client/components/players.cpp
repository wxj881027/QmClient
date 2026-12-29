/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "players.h"

#include <base/color.h>
#include <base/dbg.h>
#include <base/math.h>
#include <base/system.h>

#include <engine/client/enums.h>
#include <engine/demo.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <generated/client_data.h>
#include <generated/client_data7.h>
#include <generated/protocol.h>
#include <generated/protocol7.h>

#include <game/client/animstate.h>
#include <game/client/components/controls.h>
#include <game/client/components/effects.h>
#include <game/client/components/flow.h>
#include <game/client/components/qmclient/afk_presentation.h>
#include <game/client/components/qmclient/collision_position.h>
#include <game/client/components/qmclient/jelly_tee.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/qm_hook_coll_tuning.h>
#include <game/client/components/qmclient/qm_skin_outline.h>
#include <game/client/components/qmclient/smoothness_probe.h>
#include <game/client/components/qmclient/team_tee_glow.h>
#include <game/client/components/qmclient/tee_hue_cycle.h>
#include <game/client/components/skins.h>
#include <game/client/components/sounds.h>
#include <game/client/gameclient.h>
#include <game/collision.h>
#include <game/gamecore.h>
#include <game/mapitems.h>

// TClient
#include <game/client/components/tclient/rainbow.h>
#include <game/client/prediction/entities/character.h>

#include <algorithm>
#include <iterator>
#include <optional>

static float CalculateHandAngle(vec2 Dir, float AngleOffset)
{
	const float Angle = angle(Dir);
	if(Dir.x < 0.0f)
	{
		return Angle - AngleOffset;
	}
	else
	{
		return Angle + AngleOffset;
	}
}

static vec2 CalculateHandPosition(vec2 CenterPos, vec2 Dir, vec2 PostRotOffset)
{
	vec2 DirY = vec2(-Dir.y, Dir.x);
	if(Dir.x < 0.0f)
	{
		DirY = -DirY;
	}
	return CenterPos + Dir + Dir * PostRotOffset.x + DirY * PostRotOffset.y;
}

static int LocalDummyIndexForClient(const CGameClient *pGameClient, int ClientId)
{
	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		if(pGameClient->m_aLocalIds[Dummy] == ClientId)
			return Dummy;
	}
	return -1;
}

static bool GlintScopeAllowsClient(const CGameClient *pGameClient, int ClientId)
{
	if(ClientId < 0)
		return false;
	const int Scope = std::clamp(g_Config.m_QmGlintScope, 0, (int)qm_glint::NUM_SCOPES - 1);
	return qm_glint::ScopeAllows((qm_glint::EScope)Scope,
		ClientId == pGameClient->m_aLocalIds[0], ClientId == pGameClient->m_aLocalIds[1]);
}

constexpr int QM_WEAPON_SWITCH_ANIM_SCOPE_OWN = 0;
constexpr int QM_WEAPON_SWITCH_ANIM_SCOPE_LOCAL = 1;
constexpr int QM_WEAPON_SWITCH_ANIM_SCOPE_ALL = 2;

static bool HasQmJellyHammerImpact(const CGameClient *pGameClient, int ClientId)
{
	const int LocalDummy = LocalDummyIndexForClient(pGameClient, ClientId);
	return LocalDummy >= 0 && pGameClient->m_aConfirmedHammerHitEvent[LocalDummy];
}

static int QmWeaponAnimationTuneZone(const CGameClient *pGameClient, const CCollision *pCollision, int ClientId, const CNetObj_Character &Player)
{
	if(!pGameClient->m_GameWorld.m_WorldConfig.m_UseTuneZones)
		return 0;
	bool HasExtendedData = false;
	int TuneZoneOverride = -1;
	if(ClientId >= 0 && ClientId < MAX_CLIENTS)
	{
		const auto &Character = pGameClient->m_Snap.m_aCharacters[ClientId];
		HasExtendedData = Character.m_HasExtendedData;
		if(HasExtendedData)
			TuneZoneOverride = Character.m_ExtendedData.m_TuneZoneOverride;
	}
	return QmResolveWeaponAnimationTuneZone(HasExtendedData, TuneZoneOverride, vec2(Player.m_X, Player.m_Y), [pCollision](vec2 Position) {
		const int TileZone = pCollision->IsTune(pCollision->GetMapIndex(Position));
		return TileZone != 0 ? TileZone : pCollision->GetQmAxiomQuadTuneZone(Position);
	});
}

static bool IsSolidAt(const CCollision *pCollision, vec2 Pos)
{
	if(pCollision == nullptr || !QmCollision::CanRoundPosition(Pos))
		return false;
	return pCollision->CheckPoint(Pos.x, Pos.y);
}

static float DetectQmJellyWallImpact(const CCollision *pCollision, vec2 Position, vec2 PrevVel, vec2 Vel, bool InAir)
{
	if(InAir)
		return 0.0f;

	const float PrevSpeedX = absolute(PrevVel.x);
	const float CurSpeedX = absolute(Vel.x);
	const float SpeedDrop = PrevSpeedX - CurSpeedX;
	if(PrevSpeedX < 4.0f || SpeedDrop < 1.2f)
		return 0.0f;

	const float Side = PrevVel.x >= 0.0f ? 1.0f : -1.0f;
	const float ProbeX = Position.x + Side * 16.0f;
	const bool TouchingWall =
		IsSolidAt(pCollision, vec2(ProbeX, Position.y - 10.0f)) ||
		IsSolidAt(pCollision, vec2(ProbeX, Position.y)) ||
		IsSolidAt(pCollision, vec2(ProbeX, Position.y + 10.0f));

	if(!TouchingWall)
		return 0.0f;

	return std::clamp(SpeedDrop / 7.0f, 0.0f, 1.8f);
}

static void BuildQmJellyExtraImpulse(const CGameClient *pGameClient, const CCollision *pCollision, int ClientId, vec2 Position, vec2 PrevVel, vec2 Vel, vec2 LookDir, bool InAir, vec2 &OutExtraDeformImpulse, float &OutExtraCompression)
{
	OutExtraDeformImpulse = vec2(0.0f, 0.0f);
	OutExtraCompression = 0.0f;

	const float WallImpact = DetectQmJellyWallImpact(pCollision, Position, PrevVel, Vel, InAir);
	if(WallImpact > 0.0f)
	{
		const float BounceDir = PrevVel.x >= 0.0f ? -1.0f : 1.0f;
		OutExtraDeformImpulse.x += BounceDir * WallImpact * 0.95f;
		OutExtraCompression += WallImpact * 1.20f;
	}

	if(HasQmJellyHammerImpact(pGameClient, ClientId))
	{
		const float HitImpact = 1.05f;
		const float HorizontalKick = absolute(Vel.x - PrevVel.x) > 0.05f ? std::clamp(Vel.x - PrevVel.x, -1.0f, 1.0f) : -LookDir.x;
		OutExtraDeformImpulse.x += HorizontalKick * 0.80f * HitImpact;
		OutExtraCompression += HitImpact;
	}
}

// 描边参数统一在渲染前写进 render info；绘制本身由 CRenderTools::RenderTee6 / RenderTee7 按
// 部件完成，避免每个调用点各写一份内联描边逻辑。
static void ConfigureSkinOutline(CGameClient *pGameClient, int ClientId, CTeeRenderInfo &RenderInfo)
{
	const bool Enabled = !pGameClient->IsRenderingDummyMiniMap() && QmShouldDrawSkinOutline(ClientId,
										pGameClient->m_aLocalIds[0], pGameClient->m_aLocalIds[1], g_Config.m_QmSkinOutlineLocal != 0, g_Config.m_QmSkinOutlineOthers != 0);
	RenderInfo.m_QmSkinOutlineWidth = Enabled ? g_Config.m_QmSkinOutlineWidth : 0;
	RenderInfo.m_QmSkinOutlineColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmSkinOutlineColor)).WithAlpha(g_Config.m_QmSkinOutlineAlpha / 100.0f);
}
static bool GetWarListTeeGlowColor(CGameClient *pGameClient, int ClientId, ColorRGBA &Color)
{
	if(!g_Config.m_QmWarList || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	if(!pGameClient->m_aClients[ClientId].m_Active || !pGameClient->m_WarList.GetAnyWar(ClientId))
		return false;

	Color = pGameClient->m_WarList.GetPriorityColor(ClientId);
	return Color.a > 0.0f;
}

// 按队伍取 tee 外发光颜色：经典红蓝队取阵营色；DDRace 按 team 1..N 取 DDTeam 颜色，team 0（未组队）按配置模式取色
static bool GetTeamTeeGlowColor(CGameClient *pGameClient, int ClientId, const CTeeRenderInfo &RenderInfo, ColorRGBA &Color)
{
	if(!g_Config.m_QmTeamTeeGlow || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	const auto &ClientData = pGameClient->m_aClients[ClientId];
	if(!ClientData.m_Active)
		return false;

	if(pGameClient->IsTeamPlay())
		return QmResolveTeamPlayTeeGlowColor(true, true, ClientData.m_Team, TEAM_RED, TEAM_BLUE, Color);

	const int Team = pGameClient->m_Teams.Team(ClientId);
	// 冻结切忍者且未开启冻结染色时，从玩家原皮肤取色，避免未组队「Tee 颜色」瞬间跳成白/黑色。
	const bool UseBaseSkinColor = (RenderInfo.m_TeeRenderFlags & TEE_EFFECT_FROZEN) != 0 && !g_Config.m_QmColorFreeze;
	const CTeeRenderInfo &ColorSource = UseBaseSkinColor ? ClientData.m_RenderInfo : RenderInfo;
	const CTeeRenderInfo::CSixup &Sixup = ColorSource.m_aSixup[g_Config.m_ClDummy];
	const bool SixupBodyValid = CTeeRenderInfo::IsDrawableTexture(Sixup.PartTexture(protocol7::SKINPART_BODY));
	const ColorRGBA TeeColor = QmResolveTeeBodyGlowColor(
		SixupBodyValid,
		Sixup.m_aUseCustomColors[protocol7::SKINPART_BODY],
		Sixup.m_aColors[protocol7::SKINPART_BODY],
		Sixup.m_BloodColor,
		ColorSource.m_CustomColoredSkin,
		ColorSource.m_ColorBody,
		ColorSource.m_BloodColor);
	double Seconds = 0.0;
	if(Team == 0 && g_Config.m_QmTeamTeeGlowTeam0Mode == 3)
	{
		if(pGameClient->Client()->State() == IClient::STATE_DEMOPLAYBACK)
		{
			const IDemoPlayer::CInfo *pDemoInfo = pGameClient->DemoPlayer()->BaseInfo();
			const double TickSpeed = static_cast<double>(std::max(1, pGameClient->Client()->GameTickSpeed()));
			const double Intra = pDemoInfo->m_Paused ? 0.0 : static_cast<double>(pGameClient->Client()->IntraGameTick(g_Config.m_ClDummy));
			Seconds = (static_cast<double>(pDemoInfo->m_CurrentTick - pDemoInfo->m_FirstTick) + Intra) / TickSpeed;
		}
		else
			Seconds = time_get_nanoseconds().count() / 1000000000.0;
	}
	const ColorRGBA TeamColor = Team > 0 && Team != VANILLA_TEAM_SUPER ? pGameClient->GetDDTeamColor(Team, 0.6f) : TeeColor;
	return QmResolveTeamTeeGlowColor(true, true, Team, Team == VANILLA_TEAM_SUPER, g_Config.m_QmTeamTeeGlowTeam0Mode,
		g_Config.m_QmTeamTeeGlowColor, TeeColor, TeamColor, Seconds, ClientId, Color);
}

// 使用皮肤纯白距离场光晕遮罩绘制平滑外发光，避免黑描边贴图乘色变黑与多层硬边台阶
static void RenderTeeGlow(CRenderTools *pRenderTools, const CAnimState *pAnim, const CTeeRenderInfo &RenderInfo, int /*Emote*/, vec2 Direction, vec2 Position, float Alpha, const SQmJellyDeform &JellyDeform, ColorRGBA GlowColor, bool TeamGlow = false)
{
	const SQmTeamTeeGlowParams Params = TeamGlow ? QmResolveTeamTeeGlowParams(g_Config.m_QmTeamTeeGlowStrength, g_Config.m_QmTeamTeeGlowSize, Alpha) : QmWarListTeeGlowParams(Alpha);
	if(Params.m_Radius <= 0 || Params.m_Alpha <= 0.0f || GlowColor.a <= 0.0f)
		return;
	pRenderTools->RenderTeeGlow(pAnim, &RenderInfo, Direction, Position, GlowColor, Params.m_Radius, Params.m_Alpha,
		JellyDeform.m_BodyScale, JellyDeform.m_FeetScale, JellyDeform.m_BodyAngle, JellyDeform.m_FeetAngle);
}

void CPlayers::RenderHand(const CTeeRenderInfo *pInfo, vec2 CenterPos, vec2 Dir, float AngleOffset, vec2 PostRotOffset, float Alpha, bool Local)
{
	const vec2 HandPos = CalculateHandPosition(CenterPos, Dir, PostRotOffset);
	const float HandAngle = CalculateHandAngle(Dir, AngleOffset);
	if(CTeeRenderInfo::IsLiveDrawableTexture(Graphics(), pInfo->m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_HANDS)))
	{
		RenderHand7(pInfo, HandPos, HandAngle, Alpha);
	}
	else
	{
		const CSkin::CSkinTextures &SkinTextures = pInfo->m_CustomColoredSkin ? pInfo->m_ColorableRenderSkin : pInfo->m_OriginalRenderSkin;
		if(CTeeRenderInfo::IsLiveDrawableTexture(Graphics(), SkinTextures.m_HandsOutline) && CTeeRenderInfo::IsLiveDrawableTexture(Graphics(), SkinTextures.m_Hands))
			RenderHand6(pInfo, HandPos, HandAngle, Alpha, Local);
	}
}

void CPlayers::RenderNinjaWeapon(const CAnimState &State, const vec2 Position, const vec2 Direction, const float Alpha, const float Scale, const bool AllowEffects, const bool IsSit, const vec2 SwitchOffset, const float SwitchAngle, const bool Preview, const int GlintOwner)
{
	if(Scale <= 0.0f)
		return;
	const auto &Weapon = g_pData->m_Weapons.m_aId[WEAPON_NINJA];
	vec2 WeaponPosition = Position;
	WeaponPosition.y += Weapon.m_Offsety * Scale;
	if(IsSit)
		WeaponPosition.y += 3.0f * Scale;
	WeaponPosition += SwitchOffset * Scale;

	float Rotation;
	if(Direction.x < 0.0f)
	{
		Rotation = -pi / 2.0f - State.GetAttach()->m_Angle * pi * 2.0f + SwitchAngle;
		WeaponPosition.x -= Weapon.m_Offsetx * Scale;
		if(AllowEffects)
			GameClient()->m_Effects.PowerupShine(WeaponPosition + vec2(32.0f, 0.0f) * Scale, vec2(32.0f, 12.0f) * Scale, Alpha, Scale, Preview);
	}
	else
	{
		Rotation = -pi / 2.0f + State.GetAttach()->m_Angle * pi * 2.0f + SwitchAngle;
		if(AllowEffects)
			GameClient()->m_Effects.PowerupShine(WeaponPosition - vec2(32.0f, 0.0f) * Scale, vec2(32.0f, 12.0f) * Scale, Alpha, Scale, Preview);
	}

	if(GlintOwner >= 0 && AllowEffects && qm_glint::Style(g_Config, qm_glint::NINJA).Active())
	{
		vec2 Size;
		Graphics()->GetSpriteScale(Weapon.m_pSpriteBody, Size.x, Size.y);
		const bool DontOthers = !g_Config.m_QmRainbowOthers && GameClient()->m_Snap.m_LocalClientId != GlintOwner;
		const ColorRGBA Tint = g_Config.m_QmRainbowEnabled && g_Config.m_QmRainbowWeapon && !DontOthers ? GameClient()->m_Rainbow.m_RainbowColor.WithAlpha(Alpha) : ColorRGBA(1, 1, 1, Alpha);
		const bool Hollow = GameClient()->m_Glint.DrawMoving(*Graphics(), qm_glint::NINJA, 0, GameClient()->m_GameSkin.m_aSpriteWeapons[WEAPON_NINJA],
			{WeaponPosition, Size * (Weapon.m_VisualSize * Scale), Rotation, Alpha, Direction.x < 0}, Client()->GlobalTime(), Tint.WithAlpha(1), GlintOwner);
		Graphics()->SetColor(Tint);
		if(Hollow)
			return;
	}
	Graphics()->QuadsSetRotation(Rotation);
	Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpriteWeapons[WEAPON_NINJA]);
	const int QuadOffset = WEAPON_NINJA * 2 + (Direction.x < 0.0f ? 1 : 0);
	Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, WeaponPosition.x, WeaponPosition.y, Scale, Scale);
}

void CPlayers::RenderFrozenKatanaPreview(const vec2 Position, const vec2 Direction, const float TeeSize, const float Alpha)
{
	const float Scale = std::max(0.0f, TeeSize) / 64.0f;
	if(Scale <= 0.0f)
		return;
	CAnimState State = *CAnimState::GetIdle();
	// 使用收刀完成的忍者动画帧（attach angle = -0.25），旋转后刀身才是横的；
	// 纯 idle 的 attach angle 为 0，会把 -π/2 的刀转成竖直。
	State.Add(&g_pData->m_aAnimations[ANIM_NINJA_SWING], 1.0f, 1.0f);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
	RenderNinjaWeapon(State, Position, Direction, Alpha, Scale, true, false, vec2(0.0f, 0.0f), 0.0f, true);
	Graphics()->QuadsSetRotation(0.0f);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
}

void CPlayers::RenderHand7(const CTeeRenderInfo *pInfo, vec2 HandPos, float HandAngle, float Alpha)
{
	// in-game hand size is 15 when tee size is 64
	const float BaseSize = 15.0f * (pInfo->m_Size / 64.0f);
	IGraphics::CQuadItem QuadOutline(HandPos.x, HandPos.y, 2 * BaseSize, 2 * BaseSize);
	IGraphics::CQuadItem QuadHand = QuadOutline;

	Graphics()->TextureSet(pInfo->m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_HANDS));
	Graphics()->QuadsBegin();
	Graphics()->SetColor(pInfo->m_aSixup[g_Config.m_ClDummy].m_aColors[protocol7::SKINPART_HANDS].WithAlpha(Alpha));
	Graphics()->QuadsSetRotation(HandAngle);
	Graphics()->SelectSprite7(client_data7::SPRITE_TEE_HAND_OUTLINE);
	Graphics()->QuadsDraw(&QuadOutline, 1);
	Graphics()->SelectSprite7(client_data7::SPRITE_TEE_HAND);
	Graphics()->QuadsDraw(&QuadHand, 1);
	Graphics()->QuadsEnd();
}

void CPlayers::RenderHand6(const CTeeRenderInfo *pInfo, vec2 HandPos, float HandAngle, float Alpha, bool Local)
{
	const CSkin::CSkinTextures *pSkinTextures = pInfo->m_CustomColoredSkin ? &pInfo->m_ColorableRenderSkin : &pInfo->m_OriginalRenderSkin;

	if(!GameClient()->m_Rainbow.m_TeeScope.AppliesTo(Local))
		Graphics()->SetColor(pInfo->m_ColorBody.WithAlpha(Alpha));
	Graphics()->QuadsSetRotation(HandAngle);
	Graphics()->TextureSet(pSkinTextures->m_HandsOutline);
	Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, NUM_WEAPONS * 2, HandPos.x, HandPos.y);
	Graphics()->TextureSet(pSkinTextures->m_Hands);
	Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, NUM_WEAPONS * 2 + 1, HandPos.x, HandPos.y);
}

float CPlayers::GetPlayerTargetAngle(
	const CNetObj_Character *pPrevChar,
	const CNetObj_Character *pPlayerChar,
	int ClientId,
	float Intra)
{
	if(GameClient()->PredictDummy() && GameClient()->m_aLocalIds[!g_Config.m_ClDummy] == ClientId)
	{
		const CNetObj_PlayerInput &Input = g_Config.m_ClDummyHammer ? GameClient()->m_HammerInput : GameClient()->m_DummyInput;
		return angle(vec2(Input.m_TargetX, Input.m_TargetY));
	}

	// with dummy copy, use the same angle as local player
	if((GameClient()->m_Snap.m_LocalClientId == ClientId || (GameClient()->PredictDummy() && g_Config.m_ClDummyCopyMoves && GameClient()->m_aLocalIds[!g_Config.m_ClDummy] == ClientId)) &&
		!GameClient()->m_Snap.m_SpecInfo.m_Active && Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		// TClient
		vec2 Direction = GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy];
		if(g_Config.m_QmScaleMouseDistance)
		{
			const int MaxDistance = g_Config.m_ClDyncam ? g_Config.m_ClDyncamMaxDistance : g_Config.m_ClMouseMaxDistance;
			if(MaxDistance > 5 && MaxDistance < 1000) // Don't scale if angle bind or reduces precision
				Direction *= 1000.0f / (float)MaxDistance;
		}
		Direction.x = (int)Direction.x;
		Direction.y = (int)Direction.y;

		return angle(Direction);
	}

	// 扩展瞄准数据仍来自最新快照，普通角度随观战使用的角色样本插值。
	if(ClientId >= 0 && (!GameClient()->SpectatorInterpolationActive() || GameClient()->m_Snap.m_aCharacters[ClientId].m_HasExtendedDisplayInfo))
		Intra = Client()->IntraGameTick(g_Config.m_ClDummy);

	if(ClientId >= 0 && GameClient()->m_Snap.m_aCharacters[ClientId].m_HasExtendedDisplayInfo)
	{
		const CNetObj_DDNetCharacter *pExtendedData = &GameClient()->m_Snap.m_aCharacters[ClientId].m_ExtendedData;
		const CNetObj_DDNetCharacter *pPrevExtendedData = GameClient()->m_Snap.m_aCharacters[ClientId].m_pPrevExtendedData;
		if(pPrevExtendedData)
		{
			float MixX = mix((float)pPrevExtendedData->m_TargetX, (float)pExtendedData->m_TargetX, Intra);
			float MixY = mix((float)pPrevExtendedData->m_TargetY, (float)pExtendedData->m_TargetY, Intra);
			return angle(vec2(MixX, MixY));
		}
		else
		{
			return angle(vec2(pExtendedData->m_TargetX, pExtendedData->m_TargetY));
		}
	}
	else
	{
		// If the player moves their weapon through top, then change
		// the end angle by 2*Pi, so that the mix function will use the
		// short path and not the long one.
		if(pPlayerChar->m_Angle > (256.0f * pi) && pPrevChar->m_Angle < 0)
		{
			return mix((float)pPrevChar->m_Angle, (float)(pPlayerChar->m_Angle - 256.0f * 2 * pi), Intra) / 256.0f;
		}
		else if(pPlayerChar->m_Angle < 0 && pPrevChar->m_Angle > (256.0f * pi))
		{
			return mix((float)pPrevChar->m_Angle, (float)(pPlayerChar->m_Angle + 256.0f * 2 * pi), Intra) / 256.0f;
		}
		else
		{
			return mix((float)pPrevChar->m_Angle, (float)pPlayerChar->m_Angle, Intra) / 256.0f;
		}
	}
}

void CPlayers::RenderHookCollLine(
	const CScreenRect &ScreenRect,
	const CNetObj_Character *pPrevChar,
	const CNetObj_Character *pPlayerChar,
	int ClientId)
{
	if(GetQmFocusModeDecisions().m_HideGuideLines)
		return;

	const bool ManualHookCollVisible = GameClient()->m_Controls.m_aShowHookColl[g_Config.m_ClDummy] != 0;
	if(GameClient()->m_QmGores.ShouldHideGoresGuides(ManualHookCollVisible))
		return;

	// TClient
	if(ClientId >= 0 && GameClient()->m_aClients[ClientId].m_IsVolleyBall)
		return;

	CNetObj_Character Prev;
	CNetObj_Character Player;
	Prev = *pPrevChar;
	Player = *pPlayerChar;

	dbg_assert(in_range(ClientId, MAX_CLIENTS - 1), "invalid client id (%d)", ClientId);

	if(!GameClient()->m_GameInfo.m_AllowHookColl)
		return;

	bool Local = GameClient()->m_Snap.m_LocalClientId == ClientId;

#if defined(CONF_VIDEORECORDER)
	if(IVideo::Current() && !g_Config.m_ClVideoShowHookCollOther && !Local)
		return;
#endif

	bool Aim = (Player.m_PlayerFlags & PLAYERFLAG_AIM);
	if(!Client()->ServerCapAnyPlayerFlag())
	{
		for(int i = 0; i < NUM_DUMMIES; i++)
		{
			if(ClientId == GameClient()->m_aLocalIds[i])
			{
				Aim = GameClient()->m_Controls.m_aShowHookColl[i];
				break;
			}
		}
	}

	if(GameClient()->PredictDummy() && g_Config.m_ClDummyCopyMoves && GameClient()->m_aLocalIds[!g_Config.m_ClDummy] == ClientId)
		Aim = false; // don't use unpredicted with copy moves

	bool AlwaysRenderHookColl = (Local ? g_Config.m_ClShowHookCollOwn : g_Config.m_ClShowHookCollOther) == 2;
	bool RenderHookCollPlayer = Aim && (Local ? g_Config.m_ClShowHookCollOwn : g_Config.m_ClShowHookCollOther) > 0;
	if(Local && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		RenderHookCollPlayer = GameClient()->m_Controls.m_aShowHookColl[g_Config.m_ClDummy] && g_Config.m_ClShowHookCollOwn > 0;

	if(GameClient()->PredictDummy() && g_Config.m_ClDummyCopyMoves &&
		GameClient()->m_aLocalIds[!g_Config.m_ClDummy] == ClientId && GameClient()->m_Controls.m_aShowHookColl[g_Config.m_ClDummy] &&
		Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		RenderHookCollPlayer = g_Config.m_ClShowHookCollOther > 0;
	}

	if(!AlwaysRenderHookColl && !RenderHookCollPlayer)
		return;

	// 完全透明的提示线无需执行后面的钩子模拟。
	float Alpha = 1.0f;
	if(GameClient()->IsOtherTeam(ClientId))
		Alpha = g_Config.m_ClShowOthersAlpha / 100.0f;
	Alpha *= (float)QmHookCollAlphaPercent(Local, g_Config.m_ClHookCollAlpha, g_Config.m_ClHookCollAlphaOther) / 100;
	Alpha = GameClient()->m_FastPractice.ServerTeeAlpha(ClientId, Alpha);
	if(Alpha <= 0.0f)
		return;

	float Intra = GameClient()->CharacterIntraTick(ClientId);
	float Angle = GetPlayerTargetAngle(&Prev, &Player, ClientId, Intra);

	vec2 Direction = direction(Angle);
	vec2 Position = GameClient()->m_aClients[ClientId].m_RenderPos;

	static constexpr float HOOK_START_DISTANCE = CCharacterCore::PhysicalSize() * 1.5f;

	// When the other player isn't predicted, we don't know their tunes.
	// Use our own tunes instead. This is wrong, but a good heuristic.
	const CTuningParams &Tuning = GameClient()->HookCollTuning(ClientId);
	float HookLength = Tuning.m_HookLength;
	float HookFireSpeed = Tuning.m_HookFireSpeed;

	// janky physics
	if(HookLength < HOOK_START_DISTANCE || HookFireSpeed <= 0.0f)
		return;

	const int HookCollSize = Local ? g_Config.m_ClHookCollSize : g_Config.m_ClHookCollSizeOther;
	const vec2 ScreenSize = ScreenRect.Size();
	const float PixelPadding = std::max(ScreenSize.x / Graphics()->ScreenWidth(), ScreenSize.y / Graphics()->ScreenHeight());
	const float LinePadding = HookCollSize > 0 ? (0.5f + (HookCollSize - 1) * 0.25f) * GameClient()->m_Camera.m_Zoom + PixelPadding : PixelPadding;
	if(!m_HookCollVisibility.MayReachView(Position, HookLength, HookFireSpeed, ScreenRect.m_TopLeft, ScreenRect.m_BottomRight, LinePadding, g_Config.m_SvOldTeleportHook != 0))
		return;

	vec2 QuantizedDirection = Direction;
	vec2 StartOffset = Direction * HOOK_START_DISTANCE;
	vec2 BasePos = Position;
	vec2 LineStartPos = BasePos + StartOffset;
	vec2 SegmentStartPos = LineStartPos;

	ColorRGBA HookCollColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollColorNoColl));
	// 按下态取色候选：记录当前辅助线类型对应的"按下后"配置色，与 HookCollColor 在同一批分支处更新。
	// 默认 = 未瞄准可钩物体；碰到其他玩家/可钩物体时在下方分支更新；
	// "结果不确定"分支（多 tele 出口/计算超时直线）与"碰到其他玩家"分支同源（同样反制 TeeColl 原色），
	// 因此套用其他玩家的按下色。开关关闭时整条自动反色，不使用按下色。
	unsigned HookCollPressedColor = g_Config.m_QmHookCollPressedNoColl;
	auto &vLineSegments = m_HookCollLineScratch.m_vLineSegments;

	const int MaxHookTicks = 5 * Client()->GameTickSpeed(); // calculating above 5 seconds is very expensive and unlikely to happen

	auto AddHookPlayerSegment = [&](const vec2 &StartPos, const vec2 &EndPos, const vec2 &HookablePlayerPosition, const vec2 &HitPos) {
		HookCollColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollColorTeeColl));
		HookCollPressedColor = g_Config.m_QmHookCollPressedTee;

		// stop hookline at player circle so it looks better
		vec2 aIntersections[2];
		int NumIntersections = intersect_line_circle(StartPos, EndPos, HookablePlayerPosition, CCharacterCore::PhysicalSize() * 1.45f / 2.0f, aIntersections);
		if(NumIntersections == 2)
		{
			if(distance(Position, aIntersections[0]) < distance(Position, aIntersections[1]))
				vLineSegments.emplace_back(StartPos, aIntersections[0]);
			else
				vLineSegments.emplace_back(StartPos, aIntersections[1]);
		}
		else if(NumIntersections == 1)
		{
			vLineSegments.emplace_back(StartPos, aIntersections[0]);
		}
		else
		{
			vLineSegments.emplace_back(StartPos, HitPos);
		}
	};

	ColorRGBA HookCollTipColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollTipColor, true));
	auto &HookTipLineSegment = m_HookCollLineScratch.m_TipLine;
	if(!m_HookCollLineScratch.TryPrepare([&] {
		   // simulate the hook into the future
		   int HookTick;
		   bool HookEnteredTelehook = false;
		   for(HookTick = 0; HookTick < MaxHookTicks; ++HookTick)
		   {
			   int Tele;
			   vec2 HitPos, IntersectedPlayerPosition;
			   vec2 SegmentEndPos = SegmentStartPos + QuantizedDirection * HookFireSpeed;

			   // check if a hook would enter retracting state in this tick
			   if(distance(BasePos, SegmentEndPos) > HookLength)
			   {
				   // check if the retracting hook hits a player
				   if(!HookEnteredTelehook)
				   {
					   vec2 RetractingHookEndPos = BasePos + normalize(SegmentEndPos - BasePos) * HookLength;
					   // you can't hook a player, if the hook is behind solids, however you miss the solids as well
					   if(!QmCollision::CanQueryHookLine(SegmentStartPos, RetractingHookEndPos))
						   return false;
					   int Hit = Collision()->IntersectLineTeleHookForGuide(SegmentStartPos, RetractingHookEndPos, &HitPos, nullptr, &Tele);

					   if(GameClient()->IntersectCharacter(SegmentStartPos, HitPos, RetractingHookEndPos, ClientId, &IntersectedPlayerPosition) != -1)
					   {
						   AddHookPlayerSegment(LineStartPos, SegmentEndPos, IntersectedPlayerPosition, RetractingHookEndPos);
						   break;
					   }

					   // Retracting hooks don't go through hook teleporters
					   if(Hit && Hit != TILE_TELEINHOOK)
					   {
						   // The hook misses the player, but also misses the solid
						   vLineSegments.emplace_back(LineStartPos, SegmentStartPos);

						   // The player hook misses due to a solid
						   HookTipLineSegment = IGraphics::CLineItem(SegmentStartPos, HitPos);
						   break;
					   }

					   // we are missing the player, the solid hookline stopped already, but we want this extra line segment
					   // the player-hooking-hook is only longer, if we didn't go through a tele hook
					   HookTipLineSegment = IGraphics::CLineItem(SegmentStartPos, RetractingHookEndPos);
				   }

				   // the line is too long here, and the hook retracts, use old position
				   vLineSegments.emplace_back(LineStartPos, SegmentStartPos);
				   break;
			   }

			   // check for map collisions
			   if(!QmCollision::CanQueryHookLine(SegmentStartPos, SegmentEndPos))
				   return false;
			   int Hit = Collision()->IntersectLineTeleHookForGuide(SegmentStartPos, SegmentEndPos, &HitPos, nullptr, &Tele);

			   // check if we intersect a player
			   if(GameClient()->IntersectCharacter(SegmentStartPos, HitPos, SegmentEndPos, ClientId, &IntersectedPlayerPosition) != -1)
			   {
				   AddHookPlayerSegment(LineStartPos, HitPos, IntersectedPlayerPosition, SegmentEndPos);
				   break;
			   }

			   // we hit nothing, continue calculating segments
			   if(!Hit)
			   {
				   SegmentStartPos = SegmentEndPos;
				   SegmentStartPos.x = round_to_int(SegmentStartPos.x);
				   SegmentStartPos.y = round_to_int(SegmentStartPos.y);

				   // direction is always the same after the first tick quantization
				   if(HookTick == 0)
				   {
					   QuantizedDirection.x = round_to_int(QuantizedDirection.x * 256.0f) / 256.0f;
					   QuantizedDirection.y = round_to_int(QuantizedDirection.y * 256.0f) / 256.0f;
				   }
				   continue;
			   }

			   // we hit a solid / hook stopper
			   if(Hit != TILE_TELEINHOOK)
			   {
				   if(Hit != TILE_NOHOOK)
				   {
					   HookCollColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollColorHookableColl));
					   HookCollPressedColor = g_Config.m_QmHookCollPressedHookable;
				   }
				   vLineSegments.emplace_back(LineStartPos, HitPos);
				   break;
			   }

			   // we are hitting TILE_TELEINHOOK
			   vLineSegments.emplace_back(LineStartPos, HitPos);
			   HookEnteredTelehook = true;

			   // check tele outs
			   const std::vector<vec2> &vTeleOuts = Collision()->TeleOuts(Tele - 1);
			   if(vTeleOuts.empty())
			   {
				   // the hook gets stuck, this is a feature or a bug
				   HookCollColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollColorHookableColl));
				   HookCollPressedColor = g_Config.m_QmHookCollPressedHookable;
				   break;
			   }
			   else if(vTeleOuts.size() > 1)
			   {
				   // we don't know which teleout the hook takes, just invert the color
				   HookCollColor = QmInvertHookCollColor(color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollColorTeeColl)));
				   HookCollPressedColor = g_Config.m_QmHookCollPressedTee; // "结果不确定"：与"碰到其他玩家"同源，套用其按下色
				   break;
			   }

			   // go through one teleout, update positions and continue
			   BasePos = vTeleOuts[0];
			   LineStartPos = BasePos; // make the line start in the teleporter to prevent a gap
			   SegmentStartPos = BasePos + Direction * HOOK_START_DISTANCE;
			   if(!QmCollision::CanRoundPosition(SegmentStartPos))
				   return false;
			   SegmentStartPos.x = round_to_int(SegmentStartPos.x);
			   SegmentStartPos.y = round_to_int(SegmentStartPos.y);

			   // direction is always the same after the first tick quantization
			   if(HookTick == 0)
			   {
				   QuantizedDirection.x = round_to_int(QuantizedDirection.x * 256.0f) / 256.0f;
				   QuantizedDirection.y = round_to_int(QuantizedDirection.y * 256.0f) / 256.0f;
			   }
		   }

		   // The hook line is too expensive to calculate and didn't hit anything before, just set a straight line
		   if(HookTick >= MaxHookTicks && vLineSegments.empty())
		   {
			   // we simply don't know if we hit anything or not
			   HookCollColor = QmInvertHookCollColor(color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollColorTeeColl)));
			   HookCollPressedColor = g_Config.m_QmHookCollPressedTee; // "结果不确定"：与"碰到其他玩家"同源，套用其按下色
			   vLineSegments.emplace_back(LineStartPos, BasePos + QuantizedDirection * HookLength);
		   }

		   // add a line from the player to the start position to prevent a visual gap
		   vLineSegments.emplace_back(Position, Position + StartOffset);

		   const bool PressedHookColl = AlwaysRenderHookColl && RenderHookCollPlayer;
		   if(PressedHookColl)
		   {
			   // 按下 +showhookcoll 时的辅助线颜色：
			   // - 开关关闭：整条自动反色（与旧行为一致）；
			   // - 开关开启：按上方分支记录的线类型取对应"按下后"颜色，始终生效（默认值即高亮变体，无回退）。
			   if(g_Config.m_QmHookCollPressedCustom)
				   HookCollColor = color_cast<ColorRGBA>(ColorHSLA(HookCollPressedColor, true));
			   else
				   HookCollColor = QmInvertHookCollColor(HookCollColor);
		   }

		   // 按下态辅助线提示段：开关开启时取"按下后"颜色（始终生效）；开关关闭保持原色。
		   // 原提示段为全透明（不会渲染）时不套用按下态颜色，避免用户未开启提示段时意外画出来。
		   if(PressedHookColl && g_Config.m_QmHookCollPressedCustom && HookCollTipColor.a > 0.0f)
		   {
			   HookCollTipColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmHookCollPressedTip, true));
		   }
		   if(HookCollSize > 0)
		   {
			   const float LineWidth = 0.5f + (float)(HookCollSize - 1) * 0.25f;
			   const vec2 PerpToAngle = normalize(vec2(Direction.y, -Direction.x)) * GameClient()->m_Camera.m_Zoom;
			   m_HookCollLineScratch.PrepareQuads(PerpToAngle, LineWidth, HookCollTipColor.a > 0.0f && !g_Config.m_QmRevertHookLine);
		   }
		   return true;
	   }))
		return;

	Graphics()->TextureClear();
	if(HookCollSize > 0)
	{
		auto &vLineQuadSegments = m_HookCollLineScratch.m_vLineQuadSegments;

		Graphics()->QuadsBegin();
		Graphics()->SetColor(HookCollColor.WithMultipliedAlpha(Alpha));
		Graphics()->QuadsDrawFreeform(vLineQuadSegments.data(), vLineQuadSegments.size());
		if(m_HookCollLineScratch.m_TipQuad)
		{
			Graphics()->SetColor(HookCollTipColor.WithMultipliedAlpha(Alpha));
			Graphics()->QuadsDrawFreeform(&*m_HookCollLineScratch.m_TipQuad, 1);
		}
		Graphics()->QuadsEnd();
	}
	else
	{
		Graphics()->LinesBegin();
		Graphics()->SetColor(HookCollColor.WithMultipliedAlpha(Alpha));
		Graphics()->LinesDraw(vLineSegments.data(), vLineSegments.size());
		if(HookTipLineSegment.has_value() && HookCollTipColor.a > 0.0f && !g_Config.m_QmRevertHookLine)
		{
			Graphics()->SetColor(HookCollTipColor.WithMultipliedAlpha(Alpha));
			Graphics()->LinesDraw(&HookTipLineSegment.value(), 1);
		}
		Graphics()->LinesEnd();
	}
}

void CPlayers::RenderWeaponTrajectory(
	const CNetObj_Character *pPrevChar,
	const CNetObj_Character *pPlayerChar,
	int ClientId)
{
	GameClient()->m_QmWeaponTrajectory.Render(pPrevChar, pPlayerChar, ClientId);
}

std::optional<vec2> CPlayers::GetHookRenderPosition(const CNetObj_Character &Prev, const CNetObj_Character &Cur, int ClientId, float Intra) const
{
	if(Cur.m_HookState > 0 && Cur.m_HookedPlayer == -1 && in_range(ClientId, MAX_CLIENTS - 1))
		Intra = GameClient()->CharacterIntraTick(ClientId);

	return QmRenderedHookPosition(Prev, Cur, Intra, [&](int HookedPlayer) -> std::optional<vec2> {
		if(!in_range(HookedPlayer, MAX_CLIENTS - 1))
			return std::nullopt;
		// 服务器快照失活不代表练习分支里没有这个角色。
		if(!GameClient()->m_Snap.m_aCharacters[HookedPlayer].m_Active &&
			GameClient()->m_FastPractice.ResolvePracticeCharacter(HookedPlayer) == nullptr)
			return std::nullopt;
		if(GameClient()->PlayerGhostSettings().m_Swap && !GameClient()->SpectatorInterpolationActive() && Client()->State() != IClient::STATE_DEMOPLAYBACK && GameClient()->m_Snap.m_LocalClientId == ClientId)
			return GameClient()->GetSmoothPos(HookedPlayer);
		return GameClient()->m_aClients[HookedPlayer].m_RenderPos;
	});
}

void CPlayers::RenderHook(
	const CScreenRect &ScreenRect,
	const CNetObj_Character *pPrevChar,
	const CNetObj_Character *pPlayerChar,
	const CTeeRenderInfo *pRenderInfo,
	int ClientId,
	float Intra)
{
	const auto HookPosition = GetHookRenderPosition(*pPrevChar, *pPlayerChar, ClientId, Intra);
	if(!HookPosition)
		return;
	const vec2 HookPos = *HookPosition;

	bool OtherTeam = GameClient()->IsOtherTeam(ClientId);
	float Alpha = (OtherTeam || ClientId < 0) ? g_Config.m_ClShowOthersAlpha / 100.0f : 1.0f;
	if(ClientId == -2) // ghost
	{
		// QmClient: 查看模式（独立时间线）下回放是主内容，用不透明渲染；
		// 跑图模式保持半透明参照物语义
		Alpha = GameClient()->ReplaySessionStatus().ManualActive() ? 1.0f : g_Config.m_ClRaceGhostAlpha / 100.0f;
	}
	Alpha = GameClient()->m_FastPractice.ServerTeeAlpha(ClientId, Alpha);

	vec2 Position;
	if(in_range(ClientId, MAX_CLIENTS - 1))
		Position = GameClient()->m_aClients[ClientId].m_RenderPos;
	else
		Position = mix(vec2(pPrevChar->m_X, pPrevChar->m_Y), vec2(pPlayerChar->m_X, pPlayerChar->m_Y), Intra);

	// draw hook
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	if(ClientId < 0)
		Graphics()->SetColor(1.0f, 1.0f, 1.0f, 0.5f);

	vec2 Pos = Position;

	if((Pos.x < ScreenRect.m_TopLeft.x && HookPos.x < ScreenRect.m_TopLeft.x) ||
		(Pos.x > ScreenRect.m_BottomRight.x && HookPos.x > ScreenRect.m_BottomRight.x) ||
		(Pos.y < ScreenRect.m_TopLeft.y && HookPos.y < ScreenRect.m_TopLeft.y) ||
		(Pos.y > ScreenRect.m_BottomRight.y && HookPos.y > ScreenRect.m_BottomRight.y))
		return;

	float d = distance(Pos, HookPos);
	vec2 Dir = normalize(Pos - HookPos);

	const float HookAngle = angle(Dir) + pi;
	const bool Local = GameClient()->m_Snap.m_LocalClientId == ClientId;
	const bool DontOthers = !g_Config.m_QmRainbowOthers && !Local;
	const ColorRGBA Tint = g_Config.m_QmRainbowEnabled && g_Config.m_QmRainbowHook && !DontOthers ?
				       GameClient()->m_Rainbow.m_RainbowColor.WithAlpha(1) :
				       ColorRGBA(1, 1, 1, 1);
	static IGraphics::SRenderSpriteInfo s_aHookChainRenderInfo[1024];
	int HookChainCount = 0;
	for(int Chain = 1; Chain * 24 < d && HookChainCount < 1024; ++Chain, ++HookChainCount)
	{
		vec2 p = HookPos + Dir * (float)(Chain * 24);
		s_aHookChainRenderInfo[HookChainCount].m_Pos[0] = p.x;
		s_aHookChainRenderInfo[HookChainCount].m_Pos[1] = p.y;
		s_aHookChainRenderInfo[HookChainCount].m_Scale = 1;
		s_aHookChainRenderInfo[HookChainCount].m_Rotation = HookAngle;
	}

	const auto &Skin = GameClient()->m_GameSkin;
	if(ClientId >= 0 && !GameClient()->IsRenderingDummyMiniMap() && GlintScopeAllowsClient(GameClient(), ClientId) && qm_glint::Style(g_Config, qm_glint::HOOK).Active())
	{
		auto &Glint = GameClient()->m_Glint;
		const double Time = Client()->GlobalTime();
		const qm_glint::SPose Head{HookPos, vec2(24, 16), HookAngle, Alpha};
		const auto Trail = Glint.Track(qm_glint::HOOK, Head, Time, ClientId);
		// 钩链从钩头向玩家延伸。每一节按与钩头的距离计算转动位移，整条链共用一次速度采样。
		const auto DrawChain = [&](bool Blur) {
			qm_glint::CBatch Batch(*Graphics());
			for(int i = 0; i < HookChainCount; ++i)
			{
				const auto &Link = s_aHookChainRenderInfo[i];
				const vec2 Center(Link.m_Pos[0], Link.m_Pos[1]);
				if(Center.x < ScreenRect.m_TopLeft.x - 64 || Center.y < ScreenRect.m_TopLeft.y - 64 ||
					Center.x > ScreenRect.m_BottomRight.x + 64 || Center.y > ScreenRect.m_BottomRight.y + 64)
					continue;
				const qm_glint::SPose Pose{Center, Head.m_Size, HookAngle, Alpha};
				if(Blur)
					Glint.Blur(*Graphics(), qm_glint::HOOK, 1, Skin.m_SpriteHookChain, Pose, Trail.AtOffset(Center - HookPos), Tint, &Batch);
				else
					Glint.Draw(*Graphics(), qm_glint::HOOK, 1, Pose, Time, false, &Batch);
			}
		};
		if(g_Config.m_QmGlintHookBlur)
		{
			Glint.Blur(*Graphics(), qm_glint::HOOK, 0, Skin.m_SpriteHookHead, Head, Trail, Tint);
			DrawChain(true);
		}
		if(g_Config.m_QmGlintHookEnabled)
		{
			Glint.Draw(*Graphics(), qm_glint::HOOK, 0, Head, Time);
			DrawChain(false);
		}
	}

	Graphics()->TextureSet(Skin.m_SpriteHookHead);
	Graphics()->QuadsSetRotation(HookAngle);
	Graphics()->SetColor(Tint.WithAlpha(Alpha));
	int QuadOffset = NUM_WEAPONS * 2 + 2;
	Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, HookPos.x, HookPos.y);

	++QuadOffset;
	Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpriteHookChain);
	Graphics()->RenderQuadContainerAsSpriteMultiple(m_WeaponEmoteQuadContainerIndex, QuadOffset, HookChainCount, s_aHookChainRenderInfo);

	Graphics()->QuadsSetRotation(0);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);

	if(g_Config.m_QmRainbowEnabled && g_Config.m_QmRainbowHook && !DontOthers)
		Graphics()->SetColor(GameClient()->m_Rainbow.m_RainbowColor.WithAlpha(Alpha));

	CQmTeeRenderOverride Hand(pRenderInfo);
	if(pRenderInfo->m_Size != 64.0f)
		Hand.Edit().m_Size = 64.0f;
	RenderHand(Hand.Get(), Position, normalize(HookPos - Pos), -pi / 2, vec2(20, 0), Alpha, Local);
}

float CPlayers::PlayerRenderAlpha(int ClientId) const
{
	const bool Local = GameClient()->m_Snap.m_LocalClientId == ClientId;
	const bool OtherTeam = GameClient()->IsOtherTeam(ClientId);
	const bool Spec = GameClient()->m_Snap.m_SpecInfo.m_Active;

	const auto Ghosts = GameClient()->PlayerGhostSettings();
	float Alpha = 1.0f;
	if(OtherTeam || ClientId < 0)
		Alpha = g_Config.m_ClShowOthersAlpha / 100.0f;
	else if(Ghosts.m_ShowOthers && !Local && !Spec)
		Alpha = g_Config.m_QmPredGhostsAlpha / 100.0f;

	if(!OtherTeam && Ghosts.m_ShowOthers && !Local && g_Config.m_QmUnpredOthersInFreeze && Client()->m_IsLocalFrozen && !Spec)
		Alpha = 1.0f;

	if(ClientId == -2)
	{
		// QmClient: 查看模式下回放是主内容，用不透明渲染；跑图模式保持半透明参照物语义。
		Alpha = GameClient()->ReplaySessionStatus().ManualActive() ? 1.0f : g_Config.m_ClRaceGhostAlpha / 100.0f;
	}
	Alpha = GameClient()->m_FastPractice.ServerTeeAlpha(ClientId, Alpha);
	return std::clamp(Alpha, 0.0f, 1.0f);
}

void CPlayers::RenderPlayer(
	const CScreenRect &ScreenRect,
	const CNetObj_Character *pPrevChar,
	const CNetObj_Character *pPlayerChar,
	CQmTeeRenderOverride &Tee,
	int ClientId,
	float Intra,
	std::optional<float> AttackTimeOverride,
	bool PredictWeaponsForOverride)
{
	// 禅模式判定只取一次，避免在逐玩家渲染路径里重复解析配置。
	const SQmFocusModeDecisions Focus = GetQmFocusModeDecisions();
	CNetObj_Character Prev;
	CNetObj_Character Player;
	Prev = *pPrevChar;
	Player = *pPlayerChar;

	const bool Local = GameClient()->m_Snap.m_LocalClientId == ClientId;

	RenderTools()->m_LocalTeeRender = Local; // TClient

	const float Alpha = PlayerRenderAlpha(ClientId);
	// 练习参与者的挂机标记属于服务器世界：分身连接在服务器侧确实没有输入，
	// 但分支里它可能正在挥锤。服务器挂机不能画成坐姿，菜单挂机照常。
	const bool ServerAfk = ClientId >= 0 && GameClient()->m_aClients[ClientId].m_Afk && !GameClient()->m_FastPractice.IsPracticeParticipant(ClientId);
	const bool Afk = ClientId >= 0 && IsQmAfkForPresentation(
						  ServerAfk,
						  Client()->State() == IClient::STATE_ONLINE,
						  GameClient()->m_Menus.IsActive(),
						  ClientId,
						  GameClient()->m_Snap.m_LocalClientId);
	// TODO: snd_game_volume_others
	const float Volume = 1.0f;
	const bool AllowEffects = !GameClient()->IsRenderingDummyMiniMap();

	if(ClientId >= 0)
		Intra = GameClient()->CharacterIntraTick(ClientId);

	static float s_LastGameTickTime = Client()->GameTickTime(g_Config.m_ClDummy);
	static float s_LastPredIntraTick = Client()->PredIntraGameTick(g_Config.m_ClDummy);
	if(GameClient()->m_Snap.m_pGameInfoObj && !(GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED))
	{
		s_LastGameTickTime = Client()->GameTickTime(g_Config.m_ClDummy);
		s_LastPredIntraTick = Client()->PredIntraGameTick(g_Config.m_ClDummy);
	}

	bool PredictLocalWeapons = false;
	float AttackTime = (Client()->PrevGameTick(g_Config.m_ClDummy) - Player.m_AttackTick) / (float)Client()->GameTickSpeed() + Client()->GameTickTime(g_Config.m_ClDummy);
	float LastAttackTime = (Client()->PrevGameTick(g_Config.m_ClDummy) - Player.m_AttackTick) / (float)Client()->GameTickSpeed() + s_LastGameTickTime;
	if(ClientId >= 0 && GameClient()->m_aClients[ClientId].m_IsPredictedLocal && GameClient()->AntiPingGunfire())
	{
		PredictLocalWeapons = true;
		AttackTime = (Client()->PredIntraGameTick(g_Config.m_ClDummy) + (Client()->PredGameTick(g_Config.m_ClDummy) - 1 - Player.m_AttackTick)) / (float)Client()->GameTickSpeed();
		LastAttackTime = std::max(0.0f, (s_LastPredIntraTick + (Client()->PredGameTick(g_Config.m_ClDummy) - 1 - Player.m_AttackTick)) / (float)Client()->GameTickSpeed());
	}
	// 查看模式：挥锤/开枪相位由回放播放头推导。实时 tick 在暂停时仍在走，
	// 直接沿用会让暂停画面的锤子一直上下摆动。
	if(AttackTimeOverride.has_value())
	{
		// 回放与练习共用相位覆盖；练习参与者的枪口方向必须取分支渲染位置，
		// 不能退回服务器快照。
		PredictLocalWeapons = PredictWeaponsForOverride;
		AttackTime = *AttackTimeOverride;
		LastAttackTime = *AttackTimeOverride;
	}
	float AttackTicksPassed = AttackTime * (float)Client()->GameTickSpeed();

	float Angle = GetPlayerTargetAngle(&Prev, &Player, ClientId, Intra);

	vec2 Direction = direction(Angle);
	vec2 Position;
	if(in_range(ClientId, MAX_CLIENTS - 1))
		Position = GameClient()->m_aClients[ClientId].m_RenderPos;
	else
		Position = mix(vec2(Prev.m_X, Prev.m_Y), vec2(Player.m_X, Player.m_Y), Intra);
	vec2 PrevVel = vec2(Prev.m_VelX / 256.0f, Prev.m_VelY / 256.0f);
	vec2 Vel = mix(PrevVel, vec2(Player.m_VelX / 256.0f, Player.m_VelY / 256.0f), Intra);

	// TClient
	const auto Ghosts = GameClient()->PlayerGhostSettings();
	if(Ghosts.m_Swap && Ghosts.m_ShowOthers && !GameClient()->SpectatorInterpolationActive() && !Local && Client()->State() != IClient::STATE_DEMOPLAYBACK && ClientId >= 0)
		Position = mix(
			vec2(GameClient()->m_Snap.m_aCharacters[ClientId].m_Prev.m_X, GameClient()->m_Snap.m_aCharacters[ClientId].m_Prev.m_Y),
			vec2(GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur.m_X, GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur.m_Y),
			Client()->IntraGameTick(g_Config.m_ClDummy));

	if(!ScreenRect.Inside(Position))
		return;

	if(AllowEffects)
		GameClient()->m_Flow.Add(Position, Vel * 100.0f, 10.0f);

	// TClient
	if(ClientId >= 0 && GameClient()->m_aClients[ClientId].m_IsVolleyBall)
	{
		auto &ClientData = GameClient()->m_aClients[ClientId];
		if(AllowEffects)
		{
			const float Delta = Client()->IntraGameTickSincePrev(g_Config.m_ClDummy);
			ClientData.m_VolleyBallAngle += Vel.x * Delta / 64.0f;
			if(ClientData.m_VolleyBallAngle < 0.0f)
				ClientData.m_VolleyBallAngle += 2.0f * pi;
			else if(ClientData.m_VolleyBallAngle > 2.0f * pi)
				ClientData.m_VolleyBallAngle -= 2.0f * pi;
		}
		// Render
		const CSkin *pSkin = GameClient()->m_Skins.Find(g_Config.m_QmVolleyBallBetterBallSkin);
		if(!pSkin)
			return;
		const float Size = Tee.Get()->m_Size * 1.2f;
		Graphics()->TextureSet(pSkin->m_OriginalSkin.m_BodyOutline);
		Graphics()->QuadsBegin();
		Graphics()->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, Alpha));
		IEngineGraphics::CQuadItem QuadOutline{Position.x, Position.y, Size, Size};
		Graphics()->QuadsSetRotation(ClientData.m_VolleyBallAngle);
		Graphics()->QuadsDraw(&QuadOutline, 1);
		Graphics()->QuadsEnd();
		Graphics()->TextureSet(pSkin->m_OriginalSkin.m_Body);
		Graphics()->QuadsBegin();
		Graphics()->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, Alpha));
		Graphics()->QuadsSetRotation(ClientData.m_VolleyBallAngle);
		IEngineGraphics::CQuadItem Quad{Position.x, Position.y, Size, Size};
		Graphics()->QuadsDraw(&Quad, 1);
		Graphics()->QuadsEnd();
		return;
	}
	if(g_Config.m_QmFakeCtfFlags > 0)
		GameClient()->m_QmRenderHelpers.RenderCtfFlag(Position, Alpha);

	// 钩子和残影已经用完该角色的基础外观，正身直接复用本帧的可写副本。
	CTeeRenderInfo &RenderInfo = Tee.Edit();
	RenderInfo.m_Size = 64.0f;
	RenderInfo.m_GotAirJump = Player.m_Jumped & 2 ? false : true;

	RenderInfo.m_FeetFlipped = false;

	bool Stationary = Player.m_VelX <= 1 && Player.m_VelX >= -1;
	const auto GroundSample = QmCollision::OffsetSnapshotPosition(ivec2(Player.m_X, Player.m_Y), ivec2(0, 16));
	bool InAir = !GroundSample || !IsSolidAt(Collision(), *GroundSample);
	if(g_Config.m_QmAntiPingImproved && !Local)
		InAir = !IsSolidAt(Collision(), Position + vec2(0, 16));
	if((g_Config.m_QmMotionProbe || g_Config.m_QmInputLatencyProbe) && AllowEffects && ClientId >= 0)
	{
		const bool Predicted = GameClient()->m_aClients[ClientId].m_IsPredicted;
		const bool Snapshot = !Predicted && !GameClient()->SpectatorInterpolationActive();
		qm_smoothness::Player(*Graphics(), ClientId, Local, Predicted, Snapshot, Position, Vel, !InAir, Player.m_Direction);
	}
	bool Running = Player.m_VelX >= 5000 || Player.m_VelX <= -5000;
	bool WantOtherDir = (Player.m_Direction == -1 && Vel.x > 0) || (Player.m_Direction == 1 && Vel.x < 0);
	bool Inactive = ClientId >= 0 && (Afk || GameClient()->m_aClients[ClientId].m_Paused);
	SQmJellyDeform JellyDeform;
	if(g_Config.m_QmJellyTee && ClientId >= 0)
	{
		vec2 ExtraDeformImpulse;
		float ExtraCompression = 0.0f;
		BuildQmJellyExtraImpulse(GameClient(), Collision(), ClientId, Position, PrevVel, Vel, Direction, InAir, ExtraDeformImpulse, ExtraCompression);
		if(CQmJelly *pJellyTee = GameClient()->JellyTee())
		{
			JellyDeform = pJellyTee->GetDeform(ClientId, PrevVel, Vel, Direction, InAir, WantOtherDir, Client()->RenderFrameTime(), ExtraDeformImpulse, ExtraCompression);
		}
	}

	// evaluate animation
	float WalkTime = std::fmod(Position.x, 100.0f) / 100.0f;
	float RunTime = std::fmod(Position.x, 200.0f) / 200.0f;

	// Don't do a moon walk outside the left border
	if(WalkTime < 0.0f)
		WalkTime += 1.0f;
	if(RunTime < 0.0f)
		RunTime += 1.0f;

	CAnimState State;
	State.Set(&g_pData->m_aAnimations[ANIM_BASE], 0.0f);

	if(InAir)
	{
		State.Add(&g_pData->m_aAnimations[ANIM_INAIR], 0.0f, 1.0f); // TODO: some sort of time here
	}
	else if(Stationary)
	{
		if(Inactive)
		{
			State.Add(Direction.x < 0.0f ? &g_pData->m_aAnimations[ANIM_SIT_LEFT] : &g_pData->m_aAnimations[ANIM_SIT_RIGHT], 0.0f, 1.0f); // TODO: some sort of time here
			RenderInfo.m_FeetFlipped = true;
		}
		else
		{
			State.Add(&g_pData->m_aAnimations[ANIM_IDLE], 0.0f, 1.0f); // TODO: some sort of time here
		}
	}
	else if(!WantOtherDir)
	{
		if(Running)
			State.Add(Player.m_VelX < 0 ? &g_pData->m_aAnimations[ANIM_RUN_LEFT] : &g_pData->m_aAnimations[ANIM_RUN_RIGHT], RunTime, 1.0f);
		else
			State.Add(&g_pData->m_aAnimations[ANIM_WALK], WalkTime, 1.0f);
	}

	const float HammerAnimationTimeScale = 5.0f;
	if(Player.m_Weapon == WEAPON_HAMMER)
		State.Add(&g_pData->m_aAnimations[ANIM_HAMMER_SWING], std::clamp(LastAttackTime * HammerAnimationTimeScale, 0.0f, 1.0f), 1.0f);
	if(Player.m_Weapon == WEAPON_NINJA)
		State.Add(&g_pData->m_aAnimations[ANIM_NINJA_SWING], std::clamp(LastAttackTime * 2.0f, 0.0f, 1.0f), 1.0f);

	if(GameClient()->m_QmWeaponTrajectory.IsVisible() &&
		QmWeaponTrajectoryNinjaEnabled(Player.m_Weapon, g_Config.m_QmWeaponTrajectoryNinja != 0, Local))
	{
		vec2 NinjaEndPosition;
		if(GameClient()->m_QmWeaponTrajectory.PredictNinjaEndPosition(Position, Direction, NinjaEndPosition))
		{
			RenderTools()->RenderTee(&State, &RenderInfo, Player.m_Emote, Direction, NinjaEndPosition, 0.5f,
				JellyDeform.m_BodyScale, JellyDeform.m_FeetScale, JellyDeform.m_BodyAngle, JellyDeform.m_FeetAngle); // render ghost
		}
	}

	// do skidding
	if(AllowEffects && !InAir && WantOtherDir && length(Vel * 50) > 500.0f)
		GameClient()->m_Effects.SkidTrail(Position, Vel, Player.m_Direction, Alpha, Volume);

	// draw gun
	if(Player.m_Weapon >= 0)
	{
		if(!(RenderInfo.m_TeeRenderFlags & TEE_NO_WEAPON))
		{
			Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);

			// normal weapons
			int CurrentWeapon = std::clamp(Player.m_Weapon, 0, NUM_WEAPONS - 1);
			Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpriteWeapons[CurrentWeapon]);
			int QuadOffset = CurrentWeapon * 2 + (Direction.x < 0.0f ? 1 : 0);

			// TClient
			const bool DontOthers = !g_Config.m_QmRainbowOthers && !Local;
			const bool RainbowWeapon = g_Config.m_QmRainbowEnabled && g_Config.m_QmRainbowWeapon && !DontOthers;
			if(RainbowWeapon)
				Graphics()->SetColor(GameClient()->m_Rainbow.m_RainbowColor.WithAlpha(Alpha));

			const auto DrawWeapon = [&](vec2 Center, float Rotation) {
				const auto Target = (qm_glint::ETarget)CurrentWeapon;
				if(ClientId >= 0 && AllowEffects && GlintScopeAllowsClient(GameClient(), ClientId) && qm_glint::Style(g_Config, Target).Active())
				{
					const auto &Weapon = g_pData->m_Weapons.m_aId[CurrentWeapon];
					vec2 Size;
					Graphics()->GetSpriteScale(Weapon.m_pSpriteBody, Size.x, Size.y);
					const ColorRGBA Tint = RainbowWeapon ? GameClient()->m_Rainbow.m_RainbowColor.WithAlpha(Alpha) : ColorRGBA(1, 1, 1, Alpha);
					const bool Hollow = GameClient()->m_Glint.DrawMoving(*Graphics(), Target, 0, GameClient()->m_GameSkin.m_aSpriteWeapons[CurrentWeapon],
						{Center, Size * Weapon.m_VisualSize, Rotation, Alpha, Direction.x < 0}, Client()->GlobalTime(), Tint.WithAlpha(1), ClientId);
					Graphics()->SetColor(Tint);
					if(Hollow)
						return;
					Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpriteWeapons[CurrentWeapon]);
				}
				Graphics()->QuadsSetRotation(Rotation);
				Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, Center.x, Center.y);
			};

			float Recoil = 0.0f;
			vec2 WeaponPosition;
			bool IsSit = Inactive && !InAir && Stationary;
			const auto [WeaponSwitchOffset, WeaponSwitchAngle] = ResolveWeaponAnimation(ClientId, Prev, Player, Direction, LastAttackTime, PredictLocalWeapons);

			if(Player.m_Weapon == WEAPON_HAMMER)
			{
				// TODO: Make this less intrusive
				switch(g_Config.m_QmHammerRotatesWithCursor)
				{
				case 0:
				{
					// static position for hammer
					WeaponPosition = Position + vec2(State.GetAttach()->m_X, State.GetAttach()->m_Y);
					WeaponPosition.y += g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsety;
					if(Direction.x < 0)
						WeaponPosition.x -= g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsetx;
					if(IsSit)
						WeaponPosition.y += 3.0f;

					float Rotation;
					// if active and attack is under way, bash stuffs
					if(!Inactive || LastAttackTime * HammerAnimationTimeScale < 1.0f)
					{
						if(Direction.x < 0)
							Rotation = -pi / 2 - State.GetAttach()->m_Angle * pi * 2 + WeaponSwitchAngle;
						else
							Rotation = -pi / 2 + State.GetAttach()->m_Angle * pi * 2 + WeaponSwitchAngle;
					}
					else
					{
						Rotation = (Direction.x < 0 ? 100.0f : 500.0f) + WeaponSwitchAngle;
					}

					DrawWeapon(WeaponPosition + WeaponSwitchOffset, Rotation);
					break;
				}
				case 1:
				{
					WeaponPosition = Position + vec2(State.GetAttach()->m_X, State.GetAttach()->m_Y);
					WeaponPosition.y += g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsety;
					if(Direction.x < 0.0f)
						WeaponPosition.x -= g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsetx;
					if(IsSit)
						WeaponPosition.y += 3.0f;

					// set rotation
					float QuadsRotation = -pi / 2.0f;
					QuadsRotation += State.GetAttach()->m_Angle * (Direction.x < 0 ? -1 : 1) * pi * 2;
					QuadsRotation += Angle;
					if(Direction.x < 0.0f)
						QuadsRotation += pi;
					QuadsRotation += WeaponSwitchAngle;

					DrawWeapon(WeaponPosition + WeaponSwitchOffset, QuadsRotation);
					break;
				}
				case 2:
				{
					// TODO: should be an animation
					Recoil = 0;
					float a = AttackTicksPassed / 5.0f;
					if(a < 1)
						Recoil = std::sin(a * pi);
					WeaponPosition = Position - Direction * (Recoil * 10.0f - 5.0f);
					if(IsSit)
						WeaponPosition.y += 3.0f;

					DrawWeapon(WeaponPosition + WeaponSwitchOffset, Angle + 2 * pi + WeaponSwitchAngle);
					RenderHand(&RenderInfo,
						Position + WeaponSwitchOffset + Direction * g_pData->m_Weapons.m_aId[WEAPON_GUN].m_Offsetx - Direction * Recoil * 10.0f + vec2(0.0f, g_pData->m_Weapons.m_aId[WEAPON_GUN].m_Offsety),
						Direction, -3 * pi / 4, vec2(-15, 4), Alpha, Local);
					break;
				}
				break;
				}
			}
			else if(Player.m_Weapon == WEAPON_NINJA)
			{
				RenderNinjaWeapon(State, Position, Direction, Alpha, 1.0f, AllowEffects, IsSit, WeaponSwitchOffset, WeaponSwitchAngle, false,
					ClientId >= 0 && GlintScopeAllowsClient(GameClient(), ClientId) ? ClientId : -1);

				// HADOKEN
				if(!Focus.m_HideMuzzleEffects &&
					AttackTime <= 1.0f / 6.0f &&
					g_pData->m_Weapons.m_aId[CurrentWeapon].m_NumSpriteMuzzles)
				{
					int IteX = rand() % g_pData->m_Weapons.m_aId[CurrentWeapon].m_NumSpriteMuzzles;
					static int s_LastIteX = IteX;
					if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
					{
						const IDemoPlayer::CInfo *pInfo = DemoPlayer()->BaseInfo();
						if(pInfo->m_Paused)
							IteX = s_LastIteX;
						else
							s_LastIteX = IteX;
					}
					else
					{
						if(GameClient()->m_Snap.m_pGameInfoObj && GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED)
							IteX = s_LastIteX;
						else
							s_LastIteX = IteX;
					}
					if(g_pData->m_Weapons.m_aId[CurrentWeapon].m_aSpriteMuzzles[IteX])
					{
						vec2 HadokenDirection = QmNinjaMuzzleMotion(*pPrevChar, *pPlayerChar, ClientId, PredictLocalWeapons, GameClient()->m_Snap.m_aCharacters);
						float HadOkenAngle = 0;
						if(absolute(HadokenDirection.x) > 0.0001f || absolute(HadokenDirection.y) > 0.0001f)
						{
							HadokenDirection = normalize(HadokenDirection);
							HadOkenAngle = angle(HadokenDirection);
						}
						else
						{
							HadokenDirection = vec2(1, 0);
						}
						Graphics()->QuadsSetRotation(HadOkenAngle);
						QuadOffset = IteX * 2;
						vec2 DirY(-HadokenDirection.y, HadokenDirection.x);
						WeaponPosition = Position;
						float OffsetX = g_pData->m_Weapons.m_aId[CurrentWeapon].m_Muzzleoffsetx;
						WeaponPosition -= HadokenDirection * OffsetX;
						bool Hollow = false;
						if(ClientId >= 0 && AllowEffects && GlintScopeAllowsClient(GameClient(), ClientId) && qm_glint::Style(g_Config, qm_glint::SLASH).Active())
						{
							vec2 Size;
							Graphics()->GetSpriteScale(g_pData->m_Weapons.m_aId[CurrentWeapon].m_aSpriteMuzzles[IteX], Size.x, Size.y);
							const ColorRGBA Tint = RainbowWeapon ? GameClient()->m_Rainbow.m_RainbowColor.WithAlpha(Alpha) : ColorRGBA(1, 1, 1, Alpha);
							Hollow = GameClient()->m_Glint.DrawMoving(*Graphics(), qm_glint::SLASH, IteX, GameClient()->m_GameSkin.m_aaSpriteWeaponsMuzzles[CurrentWeapon][IteX],
								{WeaponPosition, Size * 160.0f, HadOkenAngle, Alpha}, Client()->GlobalTime(), Tint.WithAlpha(1), ClientId);
							Graphics()->QuadsSetRotation(HadOkenAngle);
							Graphics()->SetColor(Tint);
						}
						if(!Hollow)
						{
							Graphics()->TextureSet(GameClient()->m_GameSkin.m_aaSpriteWeaponsMuzzles[CurrentWeapon][IteX]);
							Graphics()->RenderQuadContainerAsSprite(m_aWeaponSpriteMuzzleQuadContainerIndex[CurrentWeapon], QuadOffset, WeaponPosition.x, WeaponPosition.y);
						}
					}
				}
			}
			else
			{
				// TODO: should be an animation
				Recoil = 0;
				float a = AttackTicksPassed / 5.0f;
				if(a < 1)
					Recoil = std::sin(a * pi);
				WeaponPosition = Position + Direction * g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsetx - Direction * Recoil * 10.0f;
				WeaponPosition.y += g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsety;
				if(IsSit)
					WeaponPosition.y += 3.0f;
				if(Player.m_Weapon == WEAPON_GUN && g_Config.m_ClOldGunPosition)
					WeaponPosition.y -= 8;
				WeaponPosition += WeaponSwitchOffset;
				DrawWeapon(WeaponPosition, State.GetAttach()->m_Angle * pi * 2 + Angle + WeaponSwitchAngle);
			}

			if(!Focus.m_HideMuzzleEffects &&
				(Player.m_Weapon == WEAPON_GUN || Player.m_Weapon == WEAPON_SHOTGUN) &&
				g_pData->m_Weapons.m_aId[CurrentWeapon].m_NumSpriteMuzzles)
			{
				float AlphaMuzzle = 0.0f;
				if(AttackTicksPassed < g_pData->m_Weapons.m_aId[CurrentWeapon].m_Muzzleduration + 3.0f)
				{
					float t = AttackTicksPassed / g_pData->m_Weapons.m_aId[CurrentWeapon].m_Muzzleduration;
					AlphaMuzzle = mix(2.0f, 0.0f, std::clamp(t, 0.0f, 1.0f));
				}
				if(AlphaMuzzle > 0.0f)
				{
					int MuzzleIteX = rand() % g_pData->m_Weapons.m_aId[CurrentWeapon].m_NumSpriteMuzzles;
					static int s_LastMuzzleIteX = MuzzleIteX;
					if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
					{
						const IDemoPlayer::CInfo *pInfo = DemoPlayer()->BaseInfo();
						if(pInfo->m_Paused)
							MuzzleIteX = s_LastMuzzleIteX;
						else
							s_LastMuzzleIteX = MuzzleIteX;
					}
					else
					{
						if(GameClient()->m_Snap.m_pGameInfoObj && GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED)
							MuzzleIteX = s_LastMuzzleIteX;
						else
							s_LastMuzzleIteX = MuzzleIteX;
					}
					if(g_pData->m_Weapons.m_aId[CurrentWeapon].m_aSpriteMuzzles[MuzzleIteX])
					{
						float OffsetY = -g_pData->m_Weapons.m_aId[CurrentWeapon].m_Muzzleoffsety;
						int MuzzleQuadOffset = MuzzleIteX * 2 + (Direction.x < 0.0f ? 1 : 0);
						if(Direction.x < 0.0f)
							OffsetY = -OffsetY;

						vec2 DirectionY(-Direction.y, Direction.x);
						vec2 MuzzlePos = WeaponPosition + Direction * g_pData->m_Weapons.m_aId[CurrentWeapon].m_Muzzleoffsetx + DirectionY * OffsetY;
						Graphics()->QuadsSetRotation(Angle);
						Graphics()->TextureSet(GameClient()->m_GameSkin.m_aaSpriteWeaponsMuzzles[CurrentWeapon][MuzzleIteX]);
						Graphics()->RenderQuadContainerAsSprite(m_aWeaponSpriteMuzzleQuadContainerIndex[CurrentWeapon], MuzzleQuadOffset, MuzzlePos.x, MuzzlePos.y);
					}
				}
			}
		}
	}

	// render the "shadow" tee
	if(g_Config.m_ClUnpredictedShadow == 3 || (Local && g_Config.m_ClUnpredictedShadow == 1) || (!Local && g_Config.m_ClUnpredictedShadow == 2))
	{
		vec2 ShadowPosition = Position;
		if(ClientId >= 0)
			ShadowPosition = mix(
				vec2(GameClient()->m_Snap.m_aCharacters[ClientId].m_Prev.m_X, GameClient()->m_Snap.m_aCharacters[ClientId].m_Prev.m_Y),
				vec2(GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur.m_X, GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur.m_Y),
				Client()->IntraGameTick(g_Config.m_ClDummy));

		// 服务器时间线上 Tee 的落点影子，练习期间和其它服务器侧 Tee 一起受
		// 影子开关约束：整组隐藏时不该只剩这一圈残影。
		const float ShadowAlpha = g_Config.m_ClUnpredictedShadowAlpha / 100.f * GameClient()->m_FastPractice.ServerTeeShadowAlpha(ClientId, GameClient()->OtherTeamAlpha(ClientId));
		if(ShadowAlpha > 0.0f)
			RenderTools()->RenderTee(&State, &RenderInfo, Player.m_Emote, Direction, ShadowPosition, ShadowAlpha, JellyDeform.m_BodyScale, JellyDeform.m_FeetScale, JellyDeform.m_BodyAngle, JellyDeform.m_FeetAngle); // render ghost
	}

	const std::chrono::nanoseconds Now = time_get_nanoseconds();
	CQmTeeRenderOverride PreviousSkin(ClientId >= 0 ? GameClient()->m_aClients[ClientId].SkinChangePreviousRenderInfo(Now) : nullptr);
	const float SkinTransitionProgress = ClientId >= 0 ? GameClient()->m_aClients[ClientId].SkinChangeTransitionProgress(Now) : 1.0f;
	const int LocalDummy = LocalDummyIndexForClient(GameClient(), ClientId);
	const bool IsDummy = LocalDummy == 1;
	const bool LocalDummyHueAllowed = LocalDummy == 0 || g_Config.m_QmCycleTeeHueDummy != 0;
	const bool LocalDummyCustomColorEnabled = LocalDummy != 0 ? g_Config.m_ClDummyUseCustomColor != 0 : g_Config.m_ClPlayerUseCustomColor != 0;
	const bool UseCustomColors = LocalDummyCustomColorEnabled;
	const bool UseCustomColors7 = IsDummy ? (g_Config.m_ClDummy7UseCustomColorBody != 0 || g_Config.m_ClDummy7UseCustomColorFeet != 0) : (g_Config.m_ClPlayer7UseCustomColorBody != 0 || g_Config.m_ClPlayer7UseCustomColorFeet != 0);
	const SQmLocalTeeHueCycleEligibility HueEligibility{
		LocalDummy >= 0,
		IsDummy,
		LocalDummyHueAllowed,
		UseCustomColors,
		UseCustomColors7,
	};
	if(QmShouldApplyLocalTeeHueCycle(HueEligibility))
	{
		SQmTeeHueCycleConfig HueCycleConfig;
		HueCycleConfig.m_Enabled = g_Config.m_QmCycleTeeHue != 0;
		HueCycleConfig.m_PlayerUsesCustomColors = true;
		HueCycleConfig.m_TClientRainbowTees = g_Config.m_QmRainbowEnabled && g_Config.m_QmRainbowTees != 0;
		HueCycleConfig.m_SpeedDegreesPerSecond = g_Config.m_QmCycleTeeHueSpeed;
		HueCycleConfig.m_TimeSeconds = Now.count() / 1000000000.0;
		HueCycleConfig.m_SixupIndex = g_Config.m_ClDummy;
		if(QmApplyTeeHueCycle(RenderInfo, HueCycleConfig) && PreviousSkin.Get())
			QmApplyTeeHueCycle(PreviousSkin.Edit(), HueCycleConfig);
	}

	ColorRGBA WarListGlowColor, TeamGlowColor;
	if(GetWarListTeeGlowColor(GameClient(), ClientId, WarListGlowColor))
	{
		RenderTeeGlow(RenderTools(), &State, RenderInfo, Player.m_Emote, Direction, Position, Alpha, JellyDeform, WarListGlowColor);
	}
	else if(GetTeamTeeGlowColor(GameClient(), ClientId, RenderInfo, TeamGlowColor))
	{
		RenderTeeGlow(RenderTools(), &State, RenderInfo, Player.m_Emote, Direction, Position, Alpha, JellyDeform, TeamGlowColor, true);
	}
	ConfigureSkinOutline(GameClient(), ClientId, RenderInfo);
	if(PreviousSkin.Get() && RenderInfo.m_QmSkinOutlineWidth > 0)
		ConfigureSkinOutline(GameClient(), ClientId, PreviousSkin.Edit());

	RenderTools()->RenderTeeWithSkinChangeTransition(&State, PreviousSkin.Get(), &RenderInfo, Player.m_Emote, Direction, Position, SkinTransitionProgress, Alpha, JellyDeform.m_BodyScale, JellyDeform.m_FeetScale, JellyDeform.m_BodyAngle, JellyDeform.m_FeetAngle);

	float TeeAnimScale, TeeBaseSize;
	CRenderTools::GetRenderTeeAnimScaleAndBaseSize(&RenderInfo, TeeAnimScale, TeeBaseSize);
	vec2 BodyPos = Position + vec2(State.GetBody()->m_X, State.GetBody()->m_Y) * TeeAnimScale;
	if(RenderInfo.m_TeeRenderFlags & TEE_EFFECT_FROZEN)
	{
		if(AllowEffects)
			GameClient()->m_Effects.FreezingFlakes(BodyPos, vec2(32, 32), Alpha);
	}
	if(RenderInfo.m_TeeRenderFlags & TEE_EFFECT_SPARKLE)
	{
		if(AllowEffects)
			GameClient()->m_Effects.SparkleTrail(BodyPos, Alpha);
	}

	if(ClientId < 0)
		return;

	int QuadOffsetToEmoticon = NUM_WEAPONS * 2 + 4;
	constexpr float EmoticonShadowOpacity = 0.75f;
	constexpr float EmoticonShadowOffsetX = 2.0f;
	constexpr float EmoticonShadowOffsetY = 2.0f;
	if((Player.m_PlayerFlags & PLAYERFLAG_CHATTING) && !GameClient()->m_aClients[ClientId].m_Afk)
	{
		int CurEmoticon = (SPRITE_DOTDOT - SPRITE_OOP);
		Graphics()->TextureSet(GameClient()->m_EmoticonsSkin.m_aSpriteEmoticons[CurEmoticon]);
		int QuadOffset = QuadOffsetToEmoticon + CurEmoticon;
		if(g_Config.m_QmEmoticonShadow)
		{
			Graphics()->SetColor(0.0f, 0.0f, 0.0f, Alpha * EmoticonShadowOpacity);
			Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, Position.x + 24.f + EmoticonShadowOffsetX, Position.y - 40.f + EmoticonShadowOffsetY);
		}
		Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
		Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, Position.x + 24.f, Position.y - 40.f);

		Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
		Graphics()->QuadsSetRotation(0);
	}

	if(g_Config.m_ClAfkEmote && Afk && ClientId != GameClient()->m_aLocalIds[!g_Config.m_ClDummy])
	{
		int CurEmoticon = (SPRITE_ZZZ - SPRITE_OOP);
		Graphics()->TextureSet(GameClient()->m_EmoticonsSkin.m_aSpriteEmoticons[CurEmoticon]);
		int QuadOffset = QuadOffsetToEmoticon + CurEmoticon;
		if(g_Config.m_QmEmoticonShadow)
		{
			Graphics()->SetColor(0.0f, 0.0f, 0.0f, Alpha * EmoticonShadowOpacity);
			Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, Position.x + 24.f + EmoticonShadowOffsetX, Position.y - 40.f + EmoticonShadowOffsetY);
		}
		Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
		Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, Position.x + 24.f, Position.y - 40.f);

		Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
		Graphics()->QuadsSetRotation(0);
	}

	if(g_Config.m_ClShowEmotes && !GameClient()->m_aClients[ClientId].m_EmoticonIgnore && GameClient()->m_aClients[ClientId].m_EmoticonStartTick != -1)
	{
		float SinceStart = (Client()->GameTick(g_Config.m_ClDummy) - GameClient()->m_aClients[ClientId].m_EmoticonStartTick) + (Client()->IntraGameTickSincePrev(g_Config.m_ClDummy) - GameClient()->m_aClients[ClientId].m_EmoticonStartFraction);
		float FromEnd = (2 * Client()->GameTickSpeed()) - SinceStart;

		if(0 <= SinceStart && FromEnd > 0)
		{
			float a = 1;

			if(FromEnd < Client()->GameTickSpeed() / 5)
				a = FromEnd / (Client()->GameTickSpeed() / 5.0f);

			float h = 1;
			if(SinceStart < Client()->GameTickSpeed() / 10)
				h = SinceStart / (Client()->GameTickSpeed() / 10.0f);

			float Wiggle = 0;
			if(SinceStart < Client()->GameTickSpeed() / 5)
				Wiggle = SinceStart / (Client()->GameTickSpeed() / 5.0f);

			float WiggleAngle = std::sin(2 * pi * Wiggle);

			Graphics()->QuadsSetRotation(pi / 6 * WiggleAngle);

			int QuadOffset = QuadOffsetToEmoticon + GameClient()->m_aClients[ClientId].m_Emoticon;
			Graphics()->TextureSet(GameClient()->m_EmoticonsSkin.m_aSpriteEmoticons[GameClient()->m_aClients[ClientId].m_Emoticon]);
			// 头顶大表情（super emote）放大并抬高，避免和普通表情叠在一起。
			const bool IsSuperEmote = GameClient()->m_Emoticon.IsLocalSuperHeadEmoticon(ClientId, GameClient()->m_aClients[ClientId].m_Emoticon);
			const float EmoticonScale = IsSuperEmote ? 2.35f : 1.0f;
			const float SuperYOffset = IsSuperEmote ? 44.0f * h : 0.0f;
			if(g_Config.m_QmEmoticonShadow)
			{
				Graphics()->SetColor(0.0f, 0.0f, 0.0f, a * Alpha * EmoticonShadowOpacity);
				Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, Position.x + EmoticonShadowOffsetX * h, Position.y - 23.f - 32.f * h - SuperYOffset + EmoticonShadowOffsetY * h, h * EmoticonScale, h * EmoticonScale);
			}
			Graphics()->SetColor(1.0f, 1.0f, 1.0f, a * Alpha);
			Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, Position.x, Position.y - 23.f - 32.f * h - SuperYOffset, h * EmoticonScale, h * EmoticonScale);

			Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
			Graphics()->QuadsSetRotation(0);
		}
	}
}

void CPlayers::RenderPlayerGhost(
	const CNetObj_Character *pPrevChar,
	const CNetObj_Character *pPlayerChar,
	const CTeeRenderInfo *pRenderInfo,
	int ClientId,
	float Intra,
	std::optional<float> AttackTimeOverride,
	bool PredictWeaponsForOverride)
{
	// 禅模式判定只取一次，避免在逐玩家渲染路径里重复解析配置。
	const SQmFocusModeDecisions Focus = GetQmFocusModeDecisions();
	CNetObj_Character Prev;
	CNetObj_Character Player;
	Prev = *pPrevChar;
	Player = *pPlayerChar;

	bool Local = GameClient()->m_Snap.m_LocalClientId == ClientId;
	bool OtherTeam = GameClient()->IsOtherTeam(ClientId);
	float Alpha = 1.0f;
	// 残影仅用于位置对比，不得重复发射武器和状态粒子。
	const bool AllowEffects = false;

	RenderTools()->m_LocalTeeRender = Local; // TClient

	const auto Ghosts = GameClient()->PlayerGhostSettings();
	bool FrozenSwappingHide = (GameClient()->m_aClients[ClientId].m_FreezeEnd > 0) && g_Config.m_QmHideFrozenGhosts && Ghosts.m_Swap;

	if(OtherTeam || ClientId < 0)
		Alpha = g_Config.m_ClShowOthersAlpha / 100.0f;
	else
		Alpha = g_Config.m_QmUnpredGhostsAlpha / 100.0f;

	if(!OtherTeam && FrozenSwappingHide)
		Alpha = 1.0f;
	// 练习期间非参与者都是服务器时间线上的参照物，与其它渲染路径共用同一组
	// 影子开关和不透明度；整组隐藏时不必再走后面的残影绘制。
	Alpha = GameClient()->m_FastPractice.ServerTeeAlpha(ClientId, Alpha);
	if(Alpha <= 0.0f)
		return;
	const bool ServerAfk = ClientId >= 0 && GameClient()->m_aClients[ClientId].m_Afk && !GameClient()->m_FastPractice.IsPracticeParticipant(ClientId);
	const bool Afk = ClientId >= 0 && IsQmAfkForPresentation(
						  ServerAfk,
						  Client()->State() == IClient::STATE_ONLINE,
						  GameClient()->m_Menus.IsActive(),
						  ClientId,
						  GameClient()->m_Snap.m_LocalClientId);

	float IntraTick = Intra;
	if(ClientId >= 0)
		IntraTick = GameClient()->CharacterIntraTick(ClientId);

	static float s_LastGameTickTime = Client()->GameTickTime(g_Config.m_ClDummy);
	static float s_LastPredIntraTick = Client()->PredIntraGameTick(g_Config.m_ClDummy);
	if(GameClient()->m_Snap.m_pGameInfoObj && !(GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED))
	{
		s_LastGameTickTime = Client()->GameTickTime(g_Config.m_ClDummy);
		s_LastPredIntraTick = Client()->PredIntraGameTick(g_Config.m_ClDummy);
	}

	bool PredictLocalWeapons = false;
	float AttackTime = (Client()->PrevGameTick(g_Config.m_ClDummy) - Player.m_AttackTick) / (float)SERVER_TICK_SPEED + Client()->GameTickTime(g_Config.m_ClDummy);
	float LastAttackTime = (Client()->PrevGameTick(g_Config.m_ClDummy) - Player.m_AttackTick) / (float)SERVER_TICK_SPEED + s_LastGameTickTime;
	if(ClientId >= 0 && GameClient()->m_aClients[ClientId].m_IsPredictedLocal && GameClient()->AntiPingGunfire())
	{
		PredictLocalWeapons = true;
		AttackTime = (Client()->PredIntraGameTick(g_Config.m_ClDummy) + (Client()->PredGameTick(g_Config.m_ClDummy) - 1 - Player.m_AttackTick)) / (float)SERVER_TICK_SPEED;
		LastAttackTime = std::max(0.0f, (s_LastPredIntraTick + (Client()->PredGameTick(g_Config.m_ClDummy) - 1 - Player.m_AttackTick)) / (float)SERVER_TICK_SPEED);
	}
	if(AttackTimeOverride.has_value())
	{
		PredictLocalWeapons = PredictWeaponsForOverride;
		AttackTime = *AttackTimeOverride;
		LastAttackTime = *AttackTimeOverride;
	}
	float AttackTicksPassed = AttackTime * (float)SERVER_TICK_SPEED;

	float Angle;
	if(Local && Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		// just use the direct input if it's the local player we are rendering
		vec2 Pos = GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy];
		if(g_Config.m_QmScaleMouseDistance)
		{
			const int MaxDistance = g_Config.m_ClDyncam ? g_Config.m_ClDyncamMaxDistance : g_Config.m_ClMouseMaxDistance;
			if(MaxDistance > 5 && MaxDistance < 1000) // Don't scale if angle bind or reduces precision
				Pos *= 1000.0f / (float)MaxDistance;
		}
		Pos.x = (int)Pos.x;
		Pos.y = (int)Pos.y;
		Angle = angle(Pos);
	}
	else
	{
		Angle = GetPlayerTargetAngle(&Prev, &Player, ClientId, IntraTick);
	}

	vec2 Direction = direction(Angle);
	vec2 Position;
	if(in_range(ClientId, MAX_CLIENTS - 1))
		Position = GameClient()->m_aClients[ClientId].m_RenderPos;
	else
		Position = mix(vec2(Prev.m_X, Prev.m_Y), vec2(Player.m_X, Player.m_Y), IntraTick);

	if(Ghosts.m_Swap)
	{
		Position = GameClient()->GetSmoothPos(ClientId);
	}
	else
	{
		if(ClientId >= 0)
			Position = mix(
				vec2(GameClient()->m_Snap.m_aCharacters[ClientId].m_Prev.m_X, GameClient()->m_Snap.m_aCharacters[ClientId].m_Prev.m_Y),
				vec2(GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur.m_X, GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur.m_Y),
				Client()->IntraGameTick(g_Config.m_ClDummy));
	}

	if(g_Config.m_QmRenderGhostAsCircle && !FrozenSwappingHide)
	{
		Graphics()->TextureClear();
		Graphics()->QuadsBegin();
		Graphics()->SetColor(pRenderInfo->m_ColorBody.r, pRenderInfo->m_ColorBody.g, pRenderInfo->m_ColorBody.b, Alpha);
		Graphics()->DrawCircle(Position.x, Position.y, 22.0f, 24);
		Graphics()->QuadsEnd();
		return;
	}

	CTeeRenderInfo RenderInfo = *pRenderInfo;
	RenderInfo.m_Size = 64.0f;
	vec2 PrevVel = vec2(Prev.m_VelX / 256.0f, Prev.m_VelY / 256.0f);
	vec2 Vel = mix(PrevVel, vec2(Player.m_VelX / 256.0f, Player.m_VelY / 256.0f), IntraTick);

	if(AllowEffects)
		GameClient()->m_Flow.Add(Position, Vel * 100.0f, 10.0f);

	RenderInfo.m_GotAirJump = Player.m_Jumped & 2 ? false : true;

	RenderInfo.m_FeetFlipped = false;

	bool Stationary = Player.m_VelX <= 1 && Player.m_VelX >= -1;
	const auto GroundSample = QmCollision::OffsetSnapshotPosition(ivec2(Player.m_X, Player.m_Y), ivec2(0, 16));
	bool InAir = !GroundSample || !IsSolidAt(Collision(), *GroundSample);
	bool Running = Player.m_VelX >= 5000 || Player.m_VelX <= -5000;
	bool WantOtherDir = (Player.m_Direction == -1 && Vel.x > 0) || (Player.m_Direction == 1 && Vel.x < 0);
	bool Inactive = Afk || GameClient()->m_aClients[ClientId].m_Paused;
	SQmJellyDeform JellyDeform;
	if(g_Config.m_QmJellyTee && ClientId >= 0)
	{
		vec2 ExtraDeformImpulse;
		float ExtraCompression = 0.0f;
		BuildQmJellyExtraImpulse(GameClient(), Collision(), ClientId, Position, PrevVel, Vel, Direction, InAir, ExtraDeformImpulse, ExtraCompression);
		if(CQmJelly *pJellyTee = GameClient()->JellyTee())
		{
			JellyDeform = pJellyTee->GetDeform(ClientId, PrevVel, Vel, Direction, InAir, WantOtherDir, Client()->RenderFrameTime(), ExtraDeformImpulse, ExtraCompression);
		}
	}

	// evaluate animation
	float WalkTime = std::fmod(Position.x, 100.0f) / 100.0f;
	float RunTime = std::fmod(Position.x, 200.0f) / 200.0f;

	// Don't do a moon walk outside the left border
	if(WalkTime < 0)
		WalkTime += 1;
	if(RunTime < 0)
		RunTime += 1;

	CAnimState State;
	State.Set(&g_pData->m_aAnimations[ANIM_BASE], 0);

	if(InAir)
	{
		State.Add(&g_pData->m_aAnimations[ANIM_INAIR], 0, 1.0f);
	}
	else if(Stationary)
	{
		if(Inactive)
		{
			State.Add(Direction.x < 0 ? &g_pData->m_aAnimations[ANIM_SIT_LEFT] : &g_pData->m_aAnimations[ANIM_SIT_RIGHT], 0, 1.0f);
			RenderInfo.m_FeetFlipped = true;
		}
		else
		{
			State.Add(&g_pData->m_aAnimations[ANIM_IDLE], 0, 1.0f);
		}
	}
	else if(!WantOtherDir)
	{
		if(Running)
			State.Add(Player.m_VelX < 0 ? &g_pData->m_aAnimations[ANIM_RUN_LEFT] : &g_pData->m_aAnimations[ANIM_RUN_RIGHT], RunTime, 1.0f);
		else
			State.Add(&g_pData->m_aAnimations[ANIM_WALK], WalkTime, 1.0f);
	}

	const float HammerAnimationTimeScale = 5.0f;
	if(Player.m_Weapon == WEAPON_HAMMER)
		State.Add(&g_pData->m_aAnimations[ANIM_HAMMER_SWING], std::clamp(LastAttackTime * HammerAnimationTimeScale, 0.0f, 1.0f), 1.0f);
	if(Player.m_Weapon == WEAPON_NINJA)
		State.Add(&g_pData->m_aAnimations[ANIM_NINJA_SWING], std::clamp(LastAttackTime * 2.0f, 0.0f, 1.0f), 1.0f);

	// do skidding
	if(AllowEffects && !InAir && WantOtherDir && length(Vel * 50) > 500.0f)
		GameClient()->m_Effects.SkidTrail(Position, Vel, Player.m_Direction, Alpha, 1.0f);

	// draw gun
	{
		if(!(RenderInfo.m_TeeRenderFlags & TEE_NO_WEAPON))
		{
			Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
			Graphics()->QuadsSetRotation(State.GetAttach()->m_Angle * pi * 2 + Angle);

			if(ClientId < 0)
				Graphics()->SetColor(1.0f, 1.0f, 1.0f, 0.5f);

			// normal weapons
			int CurrentWeapon = std::clamp(Player.m_Weapon, 0, NUM_WEAPONS - 1);
			Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpriteWeapons[CurrentWeapon]);
			int QuadOffset = CurrentWeapon * 2 + (Direction.x < 0.0f ? 1 : 0);

			// TClient
			const bool DontOthers = !g_Config.m_QmRainbowOthers && !Local;
			if(g_Config.m_QmRainbowEnabled && g_Config.m_QmRainbowWeapon && !DontOthers)
				Graphics()->SetColor(GameClient()->m_Rainbow.m_RainbowColor.WithAlpha(Alpha));

			float Recoil = 0.0f;
			vec2 WeaponPosition;
			bool IsSit = Inactive && !InAir && Stationary;
			const auto [WeaponSwitchOffset, WeaponSwitchAngle] = ResolveWeaponAnimation(ClientId, Prev, Player, Direction, LastAttackTime, PredictLocalWeapons);

			if(Player.m_Weapon == WEAPON_HAMMER)
			{
				// TODO: Make this less intrusive
				switch(g_Config.m_QmHammerRotatesWithCursor)
				{
				case 0:
				{
					// static position for hammer
					WeaponPosition = Position + vec2(State.GetAttach()->m_X, State.GetAttach()->m_Y);
					WeaponPosition.y += g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsety;
					if(Direction.x < 0)
						WeaponPosition.x -= g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsetx;
					if(IsSit)
						WeaponPosition.y += 3.0f;

					// if active and attack is under way, bash stuffs
					if(!Inactive || LastAttackTime * HammerAnimationTimeScale < 1.0f)
					{
						if(Direction.x < 0)
							Graphics()->QuadsSetRotation(-pi / 2 - State.GetAttach()->m_Angle * pi * 2 + WeaponSwitchAngle);
						else
							Graphics()->QuadsSetRotation(-pi / 2 + State.GetAttach()->m_Angle * pi * 2 + WeaponSwitchAngle);
					}
					else
					{
						Graphics()->QuadsSetRotation((Direction.x < 0 ? 100.0f : 500.0f) + WeaponSwitchAngle);
					}

					Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, WeaponPosition.x + WeaponSwitchOffset.x, WeaponPosition.y + WeaponSwitchOffset.y);
					break;
				}
				case 1:
				{
					WeaponPosition = Position + vec2(State.GetAttach()->m_X, State.GetAttach()->m_Y);
					WeaponPosition.y += g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsety;
					if(Direction.x < 0.0f)
						WeaponPosition.x -= g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsetx;
					if(IsSit)
						WeaponPosition.y += 3.0f;

					// set rotation
					float QuadsRotation = -pi / 2.0f;
					QuadsRotation += State.GetAttach()->m_Angle * (Direction.x < 0 ? -1 : 1) * pi * 2;
					QuadsRotation += Angle;
					if(Direction.x < 0.0f)
						QuadsRotation += pi;

					Graphics()->QuadsSetRotation(QuadsRotation + WeaponSwitchAngle);
					Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, WeaponPosition.x + WeaponSwitchOffset.x, WeaponPosition.y + WeaponSwitchOffset.y);
					break;
				}
				case 2:
				{
					// TODO: should be an animation
					Recoil = 0;
					float a = AttackTicksPassed / 5.0f;
					if(a < 1)
						Recoil = std::sin(a * pi);
					WeaponPosition = Position - Direction * (Recoil * 10.0f - 5.0f);
					if(IsSit)
						WeaponPosition.y += 3.0f;

					Graphics()->QuadsSetRotation(Angle + 2 * pi + WeaponSwitchAngle);
					Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, WeaponPosition.x + WeaponSwitchOffset.x, WeaponPosition.y + WeaponSwitchOffset.y);
					RenderHand(&RenderInfo,
						Position + WeaponSwitchOffset + Direction * g_pData->m_Weapons.m_aId[WEAPON_GUN].m_Offsetx - Direction * Recoil * 10.0f + vec2(0.0f, g_pData->m_Weapons.m_aId[WEAPON_GUN].m_Offsety),
						Direction, -3 * pi / 4, vec2(-15, 4), Alpha, Local);
					break;
				}
				break;
				}
			}
			else if(Player.m_Weapon == WEAPON_NINJA)
			{
				RenderNinjaWeapon(State, Position, Direction, Alpha, 1.0f, AllowEffects, IsSit, WeaponSwitchOffset, WeaponSwitchAngle);

				// HADOKEN
				if(AllowEffects && !Focus.m_HideMuzzleEffects &&
					AttackTime <= 1.0f / 6.0f &&
					g_pData->m_Weapons.m_aId[CurrentWeapon].m_NumSpriteMuzzles)
				{
					int IteX = rand() % g_pData->m_Weapons.m_aId[CurrentWeapon].m_NumSpriteMuzzles;
					static int s_LastIteX = IteX;
					if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
					{
						const IDemoPlayer::CInfo *pInfo = DemoPlayer()->BaseInfo();
						if(pInfo->m_Paused)
							IteX = s_LastIteX;
						else
							s_LastIteX = IteX;
					}
					else
					{
						if(GameClient()->m_Snap.m_pGameInfoObj && GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED)
							IteX = s_LastIteX;
						else
							s_LastIteX = IteX;
					}
					if(g_pData->m_Weapons.m_aId[CurrentWeapon].m_aSpriteMuzzles[IteX])
					{
						vec2 HadokenDirection = QmNinjaMuzzleMotion(*pPrevChar, *pPlayerChar, ClientId, PredictLocalWeapons, GameClient()->m_Snap.m_aCharacters);
						float HadOkenAngle = 0;
						if(absolute(HadokenDirection.x) > 0.0001f || absolute(HadokenDirection.y) > 0.0001f)
						{
							HadokenDirection = normalize(HadokenDirection);
							HadOkenAngle = angle(HadokenDirection);
						}
						else
						{
							HadokenDirection = vec2(1, 0);
						}
						Graphics()->QuadsSetRotation(HadOkenAngle);
						QuadOffset = IteX * 2;
						vec2 DirY(-HadokenDirection.y, HadokenDirection.x);
						WeaponPosition = Position;
						float OffsetX = g_pData->m_Weapons.m_aId[CurrentWeapon].m_Muzzleoffsetx;
						WeaponPosition -= HadokenDirection * OffsetX;
						Graphics()->TextureSet(GameClient()->m_GameSkin.m_aaSpriteWeaponsMuzzles[CurrentWeapon][IteX]);
						Graphics()->RenderQuadContainerAsSprite(m_aWeaponSpriteMuzzleQuadContainerIndex[CurrentWeapon], QuadOffset, WeaponPosition.x, WeaponPosition.y);
					}
				}
			}
			else
			{
				// TODO: should be an animation
				Recoil = 0;
				float a = AttackTicksPassed / 5.0f;
				if(a < 1)
					Recoil = std::sin(a * pi);
				WeaponPosition = Position + Direction * g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsetx - Direction * Recoil * 10.0f;
				WeaponPosition.y += g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsety;
				if(IsSit)
					WeaponPosition.y += 3.0f;
				if(Player.m_Weapon == WEAPON_GUN && g_Config.m_ClOldGunPosition)
					WeaponPosition.y -= 8;
				Graphics()->QuadsSetRotation(State.GetAttach()->m_Angle * pi * 2 + Angle + WeaponSwitchAngle);
				Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, WeaponPosition.x + WeaponSwitchOffset.x, WeaponPosition.y + WeaponSwitchOffset.y);
			}

			if(AllowEffects && !Focus.m_HideMuzzleEffects &&
				(Player.m_Weapon == WEAPON_GUN || Player.m_Weapon == WEAPON_SHOTGUN) &&
				g_pData->m_Weapons.m_aId[CurrentWeapon].m_NumSpriteMuzzles)
			{
				float AlphaMuzzle = 0.0f;
				if(AttackTicksPassed < g_pData->m_Weapons.m_aId[CurrentWeapon].m_Muzzleduration + 3.0f)
				{
					float t = AttackTicksPassed / g_pData->m_Weapons.m_aId[CurrentWeapon].m_Muzzleduration;
					AlphaMuzzle = mix(2.0f, 0.0f, std::clamp(t, 0.0f, 1.0f));
				}
				if(AlphaMuzzle > 0.0f)
				{
					int MuzzleIteX = rand() % g_pData->m_Weapons.m_aId[CurrentWeapon].m_NumSpriteMuzzles;
					static int s_LastMuzzleIteX = MuzzleIteX;
					if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
					{
						const IDemoPlayer::CInfo *pInfo = DemoPlayer()->BaseInfo();
						if(pInfo->m_Paused)
							MuzzleIteX = s_LastMuzzleIteX;
						else
							s_LastMuzzleIteX = MuzzleIteX;
					}
					else
					{
						if(GameClient()->m_Snap.m_pGameInfoObj && GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED)
							MuzzleIteX = s_LastMuzzleIteX;
						else
							s_LastMuzzleIteX = MuzzleIteX;
					}
					if(g_pData->m_Weapons.m_aId[CurrentWeapon].m_aSpriteMuzzles[MuzzleIteX])
					{
						float OffsetY = -g_pData->m_Weapons.m_aId[CurrentWeapon].m_Muzzleoffsety;
						int MuzzleQuadOffset = MuzzleIteX * 2 + (Direction.x < 0.0f ? 1 : 0);
						if(Direction.x < 0.0f)
							OffsetY = -OffsetY;

						vec2 DirectionY(-Direction.y, Direction.x);
						vec2 MuzzlePos = WeaponPosition + Direction * g_pData->m_Weapons.m_aId[CurrentWeapon].m_Muzzleoffsetx + DirectionY * OffsetY;
						Graphics()->QuadsSetRotation(Angle);
						Graphics()->TextureSet(GameClient()->m_GameSkin.m_aaSpriteWeaponsMuzzles[CurrentWeapon][MuzzleIteX]);
						Graphics()->RenderQuadContainerAsSprite(m_aWeaponSpriteMuzzleQuadContainerIndex[CurrentWeapon], MuzzleQuadOffset, MuzzlePos.x, MuzzlePos.y);
					}
				}
			}
		}
	}

	// render the "shadow" tee
	if(Local && !GameClient()->m_FastPractice.IsPracticeParticipant(ClientId) &&
		((g_Config.m_Debug && g_Config.m_ClUnpredictedShadow >= 0) || g_Config.m_ClUnpredictedShadow == 1))
	{
		vec2 ShadowPosition = Position;
		if(ClientId >= 0)
			ShadowPosition = mix(
				vec2(GameClient()->m_Snap.m_aCharacters[ClientId].m_Prev.m_X, GameClient()->m_Snap.m_aCharacters[ClientId].m_Prev.m_Y),
				vec2(GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur.m_X, GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur.m_Y),
				Client()->IntraGameTick(g_Config.m_ClDummy));

		RenderTools()->RenderTee(&State, &RenderInfo, Player.m_Emote, Direction, ShadowPosition, 0.5f, JellyDeform.m_BodyScale, JellyDeform.m_FeetScale, JellyDeform.m_BodyAngle, JellyDeform.m_FeetAngle); // render ghost
	}

	ConfigureSkinOutline(GameClient(), ClientId, RenderInfo);
	RenderTools()->RenderTee(&State, &RenderInfo, Player.m_Emote, Direction, Position, Alpha, JellyDeform.m_BodyScale, JellyDeform.m_FeetScale, JellyDeform.m_BodyAngle, JellyDeform.m_FeetAngle);

	float TeeAnimScale, TeeBaseSize;
	CRenderTools::GetRenderTeeAnimScaleAndBaseSize(&RenderInfo, TeeAnimScale, TeeBaseSize);
	vec2 BodyPos = Position + vec2(State.GetBody()->m_X, State.GetBody()->m_Y) * TeeAnimScale;
	if(RenderInfo.m_TeeRenderFlags & TEE_EFFECT_FROZEN)
	{
		if(AllowEffects)
			GameClient()->m_Effects.FreezingFlakes(BodyPos, vec2(32, 32), Alpha);
	}
	if(RenderInfo.m_TeeRenderFlags & TEE_EFFECT_SPARKLE)
	{
		if(AllowEffects)
			GameClient()->m_Effects.SparkleTrail(BodyPos, Alpha);
	}

	if(ClientId < 0)
		return;
}

bool CPlayers::IsPlayerInfoAvailable(int ClientId) const
{
	return GameClient()->m_Snap.m_aCharacters[ClientId].m_Active &&
	       !GameClient()->m_aClients[ClientId].m_PredictedDead &&
	       GameClient()->m_Snap.m_apPrevPlayerInfos[ClientId] != nullptr &&
	       GameClient()->m_Snap.m_apPlayerInfos[ClientId] != nullptr;
}

bool CPlayers::ShouldRenderWeaponAnimation(int ClientId) const
{
	if(ClientId < 0)
		return false;

	switch(std::clamp(g_Config.m_QmWeaponSwitchAnimScope, QM_WEAPON_SWITCH_ANIM_SCOPE_OWN, QM_WEAPON_SWITCH_ANIM_SCOPE_ALL))
	{
	case QM_WEAPON_SWITCH_ANIM_SCOPE_OWN:
		return ClientId == GameClient()->m_Snap.m_LocalClientId;
	case QM_WEAPON_SWITCH_ANIM_SCOPE_LOCAL:
		return GameClient()->IsLocalClientId(ClientId);
	case QM_WEAPON_SWITCH_ANIM_SCOPE_ALL:
		return true;
	default:
		return false;
	}
}

CPlayers::SWeaponAnimationPose CPlayers::ResolveWeaponAnimation(int ClientId, const CNetObj_Character &Prev, const CNetObj_Character &Player, vec2 Direction, float AttackElapsed, bool Predicted)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return {};

	const bool Demo = Client()->State() == IClient::STATE_DEMOPLAYBACK;
	const bool Paused = (Demo && DemoPlayer()->BaseInfo()->m_Paused) ||
			    (GameClient()->m_Snap.m_pGameInfoObj && (GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED));
	const int TickSpeed = Client()->GameTickSpeed();
	const double Clock = Demo ? Client()->PrevGameTick(0) / static_cast<double>(TickSpeed) + Client()->GameTickTime(0) : Client()->LocalTime();
	const bool EnabledForPlayer = ShouldRenderWeaponAnimation(ClientId);
	SQmWeaponAnimationState &State = m_aWeaponAnimationStates[ClientId];
	const bool AnimateSwitch = EnabledForPlayer && g_Config.m_QmWeaponSwitchAnim &&
				   !GameClient()->m_QmGores.ShouldSkipGoresHammerSwitchAnimation(ClientId, State.m_LastWeapon, Player.m_Weapon);
	if(State.Observe({Player.m_Weapon, Prev.m_AttackTick, Player.m_AttackTick, Clock, Paused, Predicted, AnimateSwitch}))
	{
		const int Probability = g_Config.m_QmWeaponReloadAnimProbability;
		State.m_PlayReload = EnabledForPlayer && g_Config.m_QmWeaponReloadAnim && QmWeaponUsesReloadFlip(Player.m_Weapon) &&
				     (Probability >= 100 || (Probability > 0 && QmWeaponReloadAnimationSelected(Probability, random_float())));
		if(State.m_PlayReload)
		{
			State.m_FacingLeft = Direction.x < 0.0f;
			State.m_AttackTuneZone = QmWeaponAnimationTuneZone(GameClient(), Collision(), ClientId, Player);
		}
	}

	if(State.m_PlayReload && State.m_AttackWeapon == Player.m_Weapon && EnabledForPlayer && g_Config.m_QmWeaponReloadAnim)
	{
		const float Delay = QmWeaponReloadDelaySeconds(*GameClient()->GetTuning(State.m_AttackTuneZone), Player.m_Weapon);
		const float DefaultDelay = QmWeaponReloadDelaySeconds(CTuningParams::DEFAULT, Player.m_Weapon);
		const auto Rotation = QmWeaponReloadRotation(State.ReloadElapsed(AttackElapsed, TickSpeed), Delay, DefaultDelay, TickSpeed, State.m_FacingLeft);
		return {vec2(0.0f, 0.0f), Rotation.m_Angle};
	}

	const float SwitchDuration = std::max(g_Config.m_QmWeaponSwitchAnimDurationMs, 1) / 1000.0f;
	const float Progress = State.SwitchProgress(SwitchDuration);
	if(Progress >= 1.0f)
		return {};
	const float Strength = 1.0f - QmEvaluateVisualEasing(Progress, g_Config.m_QmWeaponSwitchAnimEasing);
	return {Direction * (Strength * g_Config.m_QmWeaponSwitchAnimDistance), Strength * (g_Config.m_QmWeaponSwitchAnimRotation / 180.0f) * pi};
}

void CPlayers::OnRender()
{
	if(GameClient()->ReplaySessionStatus().ViewMode())
		return;
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	// 刷新钩子碰撞线的目标缓存：IntersectCharacter 会被每秒模拟循环调用上万次，
	// 必须在任何 RenderHookCollLine 之前完成（本帧内数据不变）。
	GameClient()->UpdateHookCollTargets();

	// 练习参与者可能不在当前服务器快照里（服务器侧死亡、暂停或短暂离线），
	// 但分支世界仍在模拟它。可用性以分支角色为准，否则画面上人会消失、碰撞体还在。
	const auto IsRenderableClient = [&](int ClientId) {
		if(GameClient()->m_FastPractice.IsPracticeCharacterHidden(ClientId))
			return false;
		return IsPlayerInfoAvailable(ClientId) ||
		       GameClient()->m_FastPractice.ResolvePracticeCharacter(ClientId) != nullptr;
	};
	const auto PracticeAttackTime = [&](int ClientId) -> std::optional<float> {
		if(!GameClient()->m_FastPractice.IsPracticeParticipant(ClientId))
			return std::nullopt;
		CCharacter *pPracticeChar = GameClient()->m_FastPractice.ResolvePracticeCharacter(ClientId);
		const CCharacterCore *pPracticeCore = nullptr;
		int PracticeTick = 0;
		if(pPracticeChar == nullptr ||
			!GameClient()->m_FastPractice.ResolvePracticeCharacterCore(ClientId, &pPracticeCore, PracticeTick) ||
			pPracticeCore == nullptr)
			return std::nullopt;
		// 分支 tick 是整数，补上练习时钟的小数相位，挥锤/忍者动画才不会 50 Hz 跳变。
		const float TickSpeed = (float)std::max(1, Client()->GameTickSpeed());
		return std::max(0.0f, (PracticeTick - 1 - pPracticeChar->GetAttackTick()) / TickSpeed +
					      GameClient()->m_FastPractice.PracticeIntraTick() / TickSpeed);
	};

	// 只检查一次快照和练习角色。钩子与正身共用本帧结果，空槽无需构造皮肤。
	CNetObj_Character aRenderCurForTee[MAX_CLIENTS];
	const bool IsTeamPlay = GameClient()->IsTeamPlay();
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		if(!IsRenderableClient(i))
		{
			m_aRenderInfo[i].SetSource(nullptr);
			continue;
		}
		const auto &ClientData = GameClient()->m_aClients[i];
		m_aRenderInfo[i].SetSource(&ClientData.m_RenderInfo);
		int Flags = 0;
		aRenderCurForTee[i] = ClientData.m_RenderCur;
		if(GameClient()->m_Emoticon.ShouldRenderLocalBlink(i))
			aRenderCurForTee[i].m_Emote = EMOTE_BLINK;

		// predict freeze skin only for local players
		bool Frozen = false;
		bool WeaponFrozen = false;
		if(i == GameClient()->m_aLocalIds[0] || i == GameClient()->m_aLocalIds[1])
		{
			const CCharacterCore &Predicted = ClientData.m_Predicted;
			if(Predicted.m_FreezeEnd != 0)
				Flags |= TEE_EFFECT_FROZEN | TEE_NO_WEAPON;
			if(Predicted.m_LiveFrozen)
				Flags |= TEE_EFFECT_FROZEN;
			if(Predicted.m_Invincible)
				Flags |= TEE_EFFECT_SPARKLE;

			WeaponFrozen = Predicted.m_FreezeEnd != 0;
			Frozen = WeaponFrozen || Predicted.m_LiveFrozen;
			// TClient
			if(GameClient()->m_QmGores.IsFastInputActive() && GameClient()->Predict())
			{
				const CCharacterCore &RegularPredicted = ClientData.m_RegularPredicted;
				WeaponFrozen = RegularPredicted.m_FreezeEnd != 0;
				Frozen = WeaponFrozen || RegularPredicted.m_LiveFrozen;
			}
		}
		else
		{
			if(ClientData.m_FreezeEnd != 0)
				Flags |= TEE_EFFECT_FROZEN | TEE_NO_WEAPON;
			if(ClientData.m_LiveFrozen)
				Flags |= TEE_EFFECT_FROZEN;
			if(ClientData.m_Invincible)
				Flags |= TEE_EFFECT_SPARKLE;

			WeaponFrozen = ClientData.m_FreezeEnd != 0;
			Frozen = WeaponFrozen || ClientData.m_LiveFrozen;
		}

		// TClient
		if(g_Config.m_QmFreezeKatana > 0 && WeaponFrozen)
		{
			aRenderCurForTee[i].m_Weapon = WEAPON_NINJA;
			Flags &= ~TEE_NO_WEAPON;
		}
		m_aRenderInfo[i].SetFlags(Flags);

		if((aRenderCurForTee[i].m_Weapon == WEAPON_NINJA || (Frozen && !GameClient()->m_GameInfo.m_NoSkinChangeForFrozen)) && g_Config.m_ClShowNinja)
		{
			m_aRenderInfo[i].Edit().ApplyNinjaSkin(NinjaTeeRenderInfo()->TeeRenderInfo(), ClientData.m_RenderInfo, g_Config.m_ClDummy, IsTeamPlay,
				g_Config.m_QmColorFreeze, g_Config.m_QmColorFreezeFeet, g_Config.m_QmColorFreezeDarken);
		}

		// 范围内的角色冻结时，身体和脚使用卡锤或卡钩的按下颜色。
		if(const auto Color = GameClient()->QmWaterHammerIndicator().HighlightColor(i))
		{
			auto &Info = m_aRenderInfo[i].Edit();
			Info.m_CustomColoredSkin = true;
			Info.m_ColorBody = *Color;
			Info.m_ColorFeet = *Color;
			Info.m_aSixup[g_Config.m_ClDummy].m_aUseCustomColors[protocol7::SKINPART_BODY] = true;
			Info.m_aSixup[g_Config.m_ClDummy].m_aUseCustomColors[protocol7::SKINPART_FEET] = true;
			Info.m_aSixup[g_Config.m_ClDummy].m_aColors[protocol7::SKINPART_BODY] = *Color;
			Info.m_aSixup[g_Config.m_ClDummy].m_aColors[protocol7::SKINPART_FEET] = *Color;
		}
	}

	// get screen edges to avoid rendering offscreen
	const CScreenRect ScreenRect = Graphics()->GetScreen();
	// 扩展 Tee 的可见区域，避免高速移动或镜头滚动时在屏幕边缘突然弹出。
	constexpr float BorderBuffer = 100.0f;
	CScreenRect PlayerScreenRect = ScreenRect;
	PlayerScreenRect.Expand(BorderBuffer);

	// render everyone else's hook, then our own
	const int LocalClientId = GameClient()->m_Snap.m_LocalClientId;
	if(!GameClient()->IsRenderingDummyMiniMap())
		GameClient()->m_Glint.BeginFrame(LocalClientId);
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(ClientId == LocalClientId || !m_aRenderInfo[ClientId].Get())
		{
			continue;
		}
		RenderHook(ScreenRect, &GameClient()->m_aClients[ClientId].m_RenderPrev, &GameClient()->m_aClients[ClientId].m_RenderCur, m_aRenderInfo[ClientId].Get(), ClientId);
	}
	if(in_range(LocalClientId, MAX_CLIENTS - 1) && m_aRenderInfo[LocalClientId].Get())
	{
		const CGameClient::CClientData *pLocalClientData = &GameClient()->m_aClients[LocalClientId];
		RenderHook(ScreenRect, &pLocalClientData->m_RenderPrev, &pLocalClientData->m_RenderCur, m_aRenderInfo[LocalClientId].Get(), LocalClientId);
	}

	// Render everyone else's tee, then either our own or the tee we are spectating.
	const bool FollowingPlayer = GameClient()->m_Snap.m_SpecInfo.m_SpectatorId != SPEC_FREEVIEW && GameClient()->m_Snap.m_SpecInfo.m_Active;
	const int RenderLastId = FollowingPlayer ? GameClient()->m_Snap.m_SpecInfo.m_SpectatorId : LocalClientId;

	// 旁观/暂停玩家自身的 Tee 不随快照下发，用 x_spec 幽灵画在其旁观位置上，
	// 否则玩家进入旁观后在世界里完全不可见。皮肤与渲染信息本帧内不变。
	const bool SpectatorTeeRenderable =
		GameClient()->m_Skins.FindOrNullptr("x_spec") != nullptr &&
		SpectatorTeeRenderInfo() != nullptr &&
		SpectatorTeeRenderInfo()->TeeRenderInfo().Valid();
	if(SpectatorTeeRenderable)
	{
		// render spectating players
		for(const auto &Client : GameClient()->m_aClients)
		{
			if(!Client.m_SpecCharPresent)
				continue;

			const int ClientId = Client.ClientId();
			float Alpha = (GameClient()->IsOtherTeam(ClientId) || ClientId < 0) ? g_Config.m_ClShowOthersAlpha / 100.f : 1.f;
			if(ClientId == -2) // ghost
			{
				Alpha = g_Config.m_ClRaceGhostAlpha / 100.f;
			}
			if(!ScreenRect.Inside(Client.m_SpecChar))
				continue;
			// 只在开启功能时查询水域，透明度与名牌保持一致。
			Alpha = ResolveQmPausedSpectatorAlpha(
				g_Config.m_QmPausedSpectatorFade != 0,
				g_Config.m_QmPausedSpectatorAlpha,
				Client.m_SpecCharPresent,
				g_Config.m_QmPausedSpectatorFade && GameClient()->QmWaterHammerIndicator().IsInPenaltyArea(Client.m_SpecChar),
				Alpha);
			RenderTools()->RenderTee(CAnimState::GetIdle(), &SpectatorTeeRenderInfo()->TeeRenderInfo(), EMOTE_BLINK, vec2(1, 0), Client.m_SpecChar, Alpha);
		}
	}

	const auto Ghosts = GameClient()->PlayerGhostSettings();
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(ClientId == RenderLastId || !m_aRenderInfo[ClientId].Get())
		{
			continue;
		}

		RenderHookCollLine(ScreenRect, &GameClient()->m_aClients[ClientId].m_RenderPrev, &GameClient()->m_aClients[ClientId].m_RenderCur, ClientId);

		if(!PlayerScreenRect.Inside(GameClient()->m_aClients[ClientId].m_RenderPos) && !(Ghosts.m_ShowOthers && Ghosts.m_Swap))
			continue;

		const auto AttackTime = PracticeAttackTime(ClientId);
		const bool HideFrozenGhost = !Ghosts.m_Swap && g_Config.m_QmHideFrozenGhosts && GameClient()->m_aClients[ClientId].m_FreezeEnd > 0;
		const bool UnpredictedInFreeze = g_Config.m_QmUnpredOthersInFreeze && Client()->m_IsLocalFrozen;
		if(Ghosts.m_ShowOthers && !HideFrozenGhost && !UnpredictedInFreeze && !GameClient()->m_Snap.m_SpecInfo.m_Active && Client()->State() != IClient::STATE_DEMOPLAYBACK)
			RenderPlayerGhost(&GameClient()->m_aClients[ClientId].m_RenderPrev, &aRenderCurForTee[ClientId], m_aRenderInfo[ClientId].Get(), ClientId, 0.0f, AttackTime, true);

		RenderPlayer(PlayerScreenRect, &GameClient()->m_aClients[ClientId].m_RenderPrev, &aRenderCurForTee[ClientId], m_aRenderInfo[ClientId], ClientId, 0.0f, AttackTime, true);
	}
	if(in_range(RenderLastId, MAX_CLIENTS - 1) && m_aRenderInfo[RenderLastId].Get())
	{
		const CGameClient::CClientData *pClientData = &GameClient()->m_aClients[RenderLastId];
		RenderHookCollLine(ScreenRect, &pClientData->m_RenderPrev, &pClientData->m_RenderCur, RenderLastId);
		RenderWeaponTrajectory(&pClientData->m_RenderPrev, &pClientData->m_RenderCur, RenderLastId);
		RenderPlayer(PlayerScreenRect, &pClientData->m_RenderPrev, &aRenderCurForTee[RenderLastId], m_aRenderInfo[RenderLastId], RenderLastId, 0.0f, PracticeAttackTime(RenderLastId), true);
	}
}

void CPlayers::CreateNinjaTeeRenderInfo()
{
	CTeeRenderInfo NinjaTeeRenderInfo;
	NinjaTeeRenderInfo.m_Size = 64.0f;
	CSkinDescriptor NinjaSkinDescriptor;
	NinjaSkinDescriptor.m_Flags |= CSkinDescriptor::FLAG_SIX;
	str_copy(NinjaSkinDescriptor.m_aSkinName, "x_ninja");
	m_pNinjaTeeRenderInfo = GameClient()->CreateManagedTeeRenderInfo(NinjaTeeRenderInfo, NinjaSkinDescriptor);
}

void CPlayers::CreateSpectatorTeeRenderInfo()
{
	CTeeRenderInfo SpectatorTeeRenderInfo;
	SpectatorTeeRenderInfo.m_Size = 64.0f;
	SpectatorTeeRenderInfo.m_TeeRenderFlags = TEE_PREVIEW_LAYER_BODY_OUTLINE;
	CSkinDescriptor SpectatorSkinDescriptor;
	SpectatorSkinDescriptor.m_Flags |= CSkinDescriptor::FLAG_SIX;
	str_copy(SpectatorSkinDescriptor.m_aSkinName, "x_spec");
	m_pSpectatorTeeRenderInfo = GameClient()->CreateManagedTeeRenderInfo(SpectatorTeeRenderInfo, SpectatorSkinDescriptor);
}

void CPlayers::OnMapLoad()
{
	// 传送层在地图加载后保持不变；两种钩子传送规则分别记录，支持运行时切换设置。
	m_HookCollVisibility.OnMapLoad(Collision()->TeleLayer(), (size_t)Collision()->GetWidth() * Collision()->GetHeight());
}

void CPlayers::ResetWeaponAnimation(int ClientId)
{
	if(ClientId >= 0 && ClientId < MAX_CLIENTS)
		m_aWeaponAnimationStates[ClientId] = {};
}

void CPlayers::OnReset()
{
	for(auto &Tee : m_aRenderInfo)
		Tee.SetSource(nullptr);
	for(auto &State : m_aWeaponAnimationStates)
		State = {};
}

void CPlayers::OnInit()
{
	OnReset();
	m_WeaponEmoteQuadContainerIndex = Graphics()->CreateQuadContainer(false);

	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);

	for(int i = 0; i < NUM_WEAPONS; ++i)
	{
		float ScaleX, ScaleY;
		Graphics()->GetSpriteScale(g_pData->m_Weapons.m_aId[i].m_pSpriteBody, ScaleX, ScaleY);
		Graphics()->QuadsSetSubset(0, 0, 1, 1);
		Graphics()->QuadContainerAddSprite(m_WeaponEmoteQuadContainerIndex, g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleX, g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleY);
		Graphics()->QuadsSetSubset(0, 1, 1, 0);
		Graphics()->QuadContainerAddSprite(m_WeaponEmoteQuadContainerIndex, g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleX, g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleY);
	}
	float ScaleX, ScaleY;

	// at the end the hand
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_WeaponEmoteQuadContainerIndex, 20.f);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_WeaponEmoteQuadContainerIndex, 20.f);

	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_WeaponEmoteQuadContainerIndex, -12.f, -8.f, 24.f, 16.f);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_WeaponEmoteQuadContainerIndex, -12.f, -8.f, 24.f, 16.f);

	for(int i = 0; i < NUM_EMOTICONS; ++i)
	{
		Graphics()->QuadsSetSubset(0, 0, 1, 1);
		Graphics()->QuadContainerAddSprite(m_WeaponEmoteQuadContainerIndex, 64.f);
	}
	Graphics()->QuadContainerUpload(m_WeaponEmoteQuadContainerIndex);

	for(int i = 0; i < NUM_WEAPONS; ++i)
	{
		m_aWeaponSpriteMuzzleQuadContainerIndex[i] = Graphics()->CreateQuadContainer(false);
		for(int n = 0; n < g_pData->m_Weapons.m_aId[i].m_NumSpriteMuzzles; ++n)
		{
			if(g_pData->m_Weapons.m_aId[i].m_aSpriteMuzzles[n])
			{
				if(i == WEAPON_GUN || i == WEAPON_SHOTGUN)
				{
					// TODO: hardcoded for now to get the same particle size as before
					Graphics()->GetSpriteScaleImpl(96, 64, ScaleX, ScaleY);
				}
				else
				{
					Graphics()->GetSpriteScale(g_pData->m_Weapons.m_aId[i].m_aSpriteMuzzles[n], ScaleX, ScaleY);
				}
			}

			float SWidth = (g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleX) * (4.0f / 3.0f);
			float SHeight = g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleY;

			Graphics()->QuadsSetSubset(0, 0, 1, 1);
			if(WEAPON_NINJA == i)
				Graphics()->QuadContainerAddSprite(m_aWeaponSpriteMuzzleQuadContainerIndex[i], 160.f * ScaleX, 160.f * ScaleY);
			else
				Graphics()->QuadContainerAddSprite(m_aWeaponSpriteMuzzleQuadContainerIndex[i], SWidth, SHeight);

			Graphics()->QuadsSetSubset(0, 1, 1, 0);
			if(WEAPON_NINJA == i)
				Graphics()->QuadContainerAddSprite(m_aWeaponSpriteMuzzleQuadContainerIndex[i], 160.f * ScaleX, 160.f * ScaleY);
			else
				Graphics()->QuadContainerAddSprite(m_aWeaponSpriteMuzzleQuadContainerIndex[i], SWidth, SHeight);
		}
		Graphics()->QuadContainerUpload(m_aWeaponSpriteMuzzleQuadContainerIndex[i]);
	}

	Graphics()->QuadsSetSubset(0.f, 0.f, 1.f, 1.f);
	Graphics()->QuadsSetRotation(0.f);

	CreateNinjaTeeRenderInfo();
	CreateSpectatorTeeRenderInfo();
}
