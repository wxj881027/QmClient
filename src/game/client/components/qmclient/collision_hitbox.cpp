// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include "collision_hitbox.h"

#include "collision_hitbox_projectile_logic.h"
#include "collision_position.h"
#include "item_render_math.h"

#include <base/log.h>
#include <base/math.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/demo_display.h>
#include <game/client/gameclient.h>
#include <game/client/laser_data.h>
#include <game/client/pickup_data.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/projectile_data.h>
#include <game/gamecore.h>
#include <game/mapitems.h>

#include <algorithm>
#include <cmath>
#include <vector>

static constexpr size_t MAX_HITBOX_MAP_TILES = 4096 * 4096;
static constexpr float STROKE_FEATHER_PIXELS = 1.25f;

template<int MaxEdges, typename TEmitEdges>
static void DrawHitboxStroke(IGraphics &Graphics, ColorRGBA Color, float Feather, const TEmitEdges &EmitEdges)
{
	IGraphics::CFreeformItem aQuads[MaxEdges * 2];
	int NumQuads = 0;
	EmitEdges([&](vec2 From, vec2 To, vec2 FromNormal, vec2 ToNormal) {
		const vec2 FromOffset = FromNormal * Feather;
		const vec2 ToOffset = ToNormal * Feather;
		// 判定轮廓是线条中心，向两侧逐渐淡出。
		aQuads[NumQuads++] = IGraphics::CFreeformItem(From, To, From + FromOffset, To + ToOffset);
		aQuads[NumQuads++] = IGraphics::CFreeformItem(To, From, To - ToOffset, From - FromOffset);
	});
	if(NumQuads == 0)
		return;
	const ColorRGBA Transparent = Color.WithAlpha(0.0f);
	Graphics.SetColor4(Color, Color, Transparent, Transparent);
	Graphics.QuadsDrawFreeform(aQuads, NumQuads);
}

static ECollisionHitboxType HitboxTileType(int Tile)
{
	switch(Tile)
	{
	case TILE_SOLID:
	case TILE_NOHOOK:
		return HITBOX_SOLID;
	case TILE_FREEZE:
	case TILE_LFREEZE:
		return HITBOX_FREEZE;
	case TILE_DFREEZE:
		return HITBOX_DFREEZE;
	case TILE_DEATH:
		return HITBOX_DEATH;
	default:
		return HITBOX_NONE;
	}
}

float CCollisionHitbox::HitboxAlpha() const
{
	const int Alpha = HitboxModeEnabled() ? g_Config.m_QmHitboxAlpha : g_Config.m_QmCollisionHitboxAlpha;
	return std::clamp(Alpha, 0, 100) / 100.0f;
}

bool CCollisionHitbox::HitboxModeEnabled() const
{
	return g_Config.m_QmHitboxMode != 0;
}

ColorRGBA CCollisionHitbox::FreezeColor(float Alpha) const
{
	const int ColorConfig = HitboxModeEnabled() ? g_Config.m_QmHitboxColorFreeze : g_Config.m_QmCollisionHitboxColorFreeze;
	ColorRGBA Color = color_cast<ColorRGBA>(ColorHSLA(ColorConfig));
	Color.a = Alpha;
	return Color;
}

ColorRGBA CCollisionHitbox::TeeColor(int ClientId, float Alpha) const
{
	ColorRGBA Color = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmHitboxColorTee));
	if(ClientId == GameClient()->m_aLocalIds[g_Config.m_ClDummy])
		Color.a = Alpha;
	else if(ClientId == GameClient()->m_aLocalIds[0] || ClientId == GameClient()->m_aLocalIds[1])
		Color.a = Alpha * 0.8f;
	else
		Color.a = Alpha * 0.6f;
	return Color;
}

ColorRGBA CCollisionHitbox::WeaponColor(float Alpha) const
{
	ColorRGBA Color = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmHitboxColorWeapon));
	Color.a = Alpha;
	return Color;
}

void CCollisionHitbox::DrawLine(vec2 From, vec2 To, ColorRGBA Color)
{
	if(Color.a <= 0.0f)
		return;

	const vec2 Delta = To - From;
	const float Length = length(Delta);
	if(Length <= 0.0f || !std::isfinite(Length))
		return;
	const vec2 Normal = vec2(-Delta.y, Delta.x) / Length;
	DrawHitboxStroke<1>(*Graphics(), Color, m_WorldUnitsPerPixel * STROKE_FEATHER_PIXELS, [&](const auto &EmitEdge) {
		EmitEdge(From, To, Normal, Normal);
	});
}

void CCollisionHitbox::DrawCross(vec2 Position, float Size, ColorRGBA Color)
{
	if(Color.a <= 0.0f)
		return;

	const vec2 Horizontal(Size, 0.0f);
	const vec2 Vertical(0.0f, Size);
	const float Feather = std::min(m_WorldUnitsPerPixel * STROKE_FEATHER_PIXELS, Size * 0.5f);
	DrawHitboxStroke<2>(*Graphics(), Color, Feather, [&](const auto &EmitEdge) {
		EmitEdge(Position - Horizontal, Position + Horizontal, vec2(0.0f, 1.0f), vec2(0.0f, 1.0f));
		EmitEdge(Position - Vertical, Position + Vertical, vec2(-1.0f, 0.0f), vec2(-1.0f, 0.0f));
	});
}

void CCollisionHitbox::DrawCircleOutline(vec2 Center, float Radius, ColorRGBA Color)
{
	if(Radius <= 0.0f || Color.a <= 0.0f)
		return;

	const int Segments = QmHitboxCircleSegments(Radius / m_WorldUnitsPerPixel);
	const vec2 *pDirections = m_CircleDirections.Get(Segments);
	const float Feather = std::min(m_WorldUnitsPerPixel * STROKE_FEATHER_PIXELS, Radius * 0.5f);
	DrawHitboxStroke<CQmHitboxCircleDirections::MAX_SEGMENTS>(*Graphics(), Color, Feather, [&](const auto &EmitEdge) {
		vec2 From = Center + pDirections[0] * Radius;
		for(int Segment = 0; Segment < Segments; ++Segment)
		{
			const vec2 ToNormal = pDirections[Segment + 1 == Segments ? 0 : Segment + 1];
			const vec2 To = Center + ToNormal * Radius;
			EmitEdge(From, To, pDirections[Segment], ToNormal);
			From = To;
		}
	});
}

void CCollisionHitbox::DrawBoxOutline(vec2 Center, float Radius, ColorRGBA Color)
{
	if(Radius <= 0.0f || Color.a <= 0.0f)
		return;

	const vec2 aCorners[] = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}};
	const float Feather = std::min(m_WorldUnitsPerPixel * STROKE_FEATHER_PIXELS, Radius * 0.5f);
	DrawHitboxStroke<4>(*Graphics(), Color, Feather, [&](const auto &EmitEdge) {
		for(int Index = 0; Index < 4; ++Index)
		{
			const vec2 From = aCorners[Index];
			const vec2 To = aCorners[(Index + 1) % 4];
			EmitEdge(Center + From * Radius, Center + To * Radius, From, To);
		}
	});
}

void CCollisionHitbox::DrawCapsuleOutline(vec2 From, vec2 To, float Radius, ColorRGBA Color)
{
	if(Radius <= 0.0f || Color.a <= 0.0f)
		return;

	const int ArcSegments = (QmHitboxCircleSegments(Radius / m_WorldUnitsPerPixel) + 1) / 2;
	const float Feather = std::min(m_WorldUnitsPerPixel * STROKE_FEATHER_PIXELS, Radius * 0.5f);
	DrawHitboxStroke<COLLISION_HITBOX_CAPSULE_MAX_LINES>(*Graphics(), Color, Feather, [&](const auto &EmitEdge) {
		BuildHitboxCapsuleEdges(From, To, Radius, ArcSegments, EmitEdge);
	});
}

bool CCollisionHitbox::GetProjectileRenderPosition(const CProjectileData &Projectile, bool IsOtherTeam, vec2 &Position, vec2 &PreviousPosition) const
{
	if(!Projectile.HasValidStart())
		return false;
	const int Weapon = std::clamp(Projectile.m_Type, 0, NUM_WEAPONS - 1);
	float Curvature = 0.0f;
	float Speed = 0.0f;
	const int TuneZone = std::clamp(Projectile.m_TuneZone, 0, NUM_TUNEZONES - 1);
	const CTuningParams *pTuning = GameClient()->GetTuning(TuneZone);
	if(Weapon == WEAPON_GRENADE)
	{
		Curvature = pTuning->m_GrenadeCurvature;
		Speed = pTuning->m_GrenadeSpeed;
	}
	else if(Weapon == WEAPON_SHOTGUN)
	{
		Curvature = pTuning->m_ShotgunCurvature;
		Speed = pTuning->m_ShotgunSpeed;
	}
	else if(Weapon == WEAPON_GUN)
	{
		Curvature = pTuning->m_GunCurvature;
		Speed = pTuning->m_GunSpeed;
	}
	else
	{
		return false;
	}

	bool LocalPlayerInGame = false;
	if(GameClient()->m_Snap.m_pLocalInfo)
		LocalPlayerInGame = GameClient()->m_aClients[GameClient()->m_Snap.m_pLocalInfo->m_ClientId].m_Team != TEAM_SPECTATORS;

	static float s_LastGameTickTime = Client()->GameTickTime(g_Config.m_ClDummy);
	if(GameClient()->m_Snap.m_pGameInfoObj && !(GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED))
		s_LastGameTickTime = Client()->GameTickTime(g_Config.m_ClDummy);

	const int PredictionTick = Client()->GetPredictionTick();

	float CurrentTime;
	if(GameClient()->Predict() && GameClient()->AntiPingGrenade() && LocalPlayerInGame && !IsOtherTeam)
		CurrentTime = (QmItemTickDelta(PredictionTick, Projectile.m_StartTick, -1) + Client()->PredIntraGameTick(g_Config.m_ClDummy)) / (float)Client()->GameTickSpeed();
	else
		CurrentTime = QmItemTickDelta(Client()->PrevGameTick(g_Config.m_ClDummy), Projectile.m_StartTick) / (float)Client()->GameTickSpeed() + s_LastGameTickTime;

	if(CurrentTime < 0.0f)
	{
		if(CurrentTime > -s_LastGameTickTime / 2.0f)
			CurrentTime = 0.0f;
		else
			return false;
	}

	return Projectile.TryCalcPositions(Curvature, Speed, CurrentTime, CurrentTime - 0.001f, Position, PreviousPosition);
}

void CCollisionHitbox::OnMapLoad()
{
	m_MapPreparation.Reset();
	m_MapDataSize = {0, 0};
	std::vector<int>().swap(m_vMapData);
}

CMapLoadTask CCollisionHitbox::PrepareMap()
{
	CMapLoadSliceBudget SliceBudget;
	try
	{
		const CCollision *pCollision = Collision();
		const CTile *pGameTiles = pCollision->GameLayer();
		const ivec2 MapSize(pCollision->GetWidth(), pCollision->GetHeight());

		size_t NumTiles = 0;
		if(pGameTiles && MapSize.x > 0 && MapSize.y > 0)
		{
			const size_t MapWidth = static_cast<size_t>(MapSize.x);
			const size_t MapHeight = static_cast<size_t>(MapSize.y);
			if(MapWidth <= MAX_HITBOX_MAP_TILES / MapHeight)
				NumTiles = MapWidth * MapHeight;
			else
				log_warn("collision_hitbox", "Map too large for hitbox cache: %dx%d", MapSize.x, MapSize.y);
		}

		if(NumTiles == 0)
			co_return;
		m_vMapData.reserve(NumTiles);

		// 碰撞系统按游戏层宽高索引两层，前景层加载失败时只使用游戏层。
		const CTile *pFrontTiles = pCollision->FrontLayer();
		for(size_t Index = 0; Index < NumTiles; ++Index)
		{
			if(Index % 256 == 0 && SliceBudget.Expired())
				co_await std::suspend_always{};
			const auto GameType = HitboxTileType(pGameTiles[Index].m_Index);
			m_vMapData.push_back(pFrontTiles ? std::max(GameType, HitboxTileType(pFrontTiles[Index].m_Index)) : GameType);
		}
		m_MapDataSize = MapSize;
	}
	catch(...)
	{
		// 可选缓存准备失败时释放存储，连接继续初始化。
		std::vector<int>().swap(m_vMapData);
	}
}

void CCollisionHitbox::RenderTileHitboxes(const CQmHitboxView &View)
{
	if(m_vMapData.empty())
		return;

	const float Scale = 32.0f;
	const float Alpha = View.m_Alpha;
	const ColorRGBA Freeze = FreezeColor(Alpha);
	const auto Range = QmCalcHitboxTileRange(View.m_Screen.m_TopLeft, View.m_Screen.m_BottomRight, ivec2(Graphics()->ScreenWidth(), Graphics()->ScreenHeight()), m_MapDataSize);
	if(!Range)
		return;
	const int StartY = Range->m_Begin.y;
	const int StartX = Range->m_Begin.x;
	const int EndY = Range->m_End.y;
	const int EndX = Range->m_End.x;

	auto GetTile = [&](int x, int y) -> int {
		if(x < 0 || x >= m_MapDataSize.x || y < 0 || y >= m_MapDataSize.y)
			return HITBOX_NONE;
		return m_vMapData[y * m_MapDataSize.x + x];
	};

	Graphics()->TextureClear();
	Graphics()->LinesBegin();

	for(int y = StartY; y < EndY; y++)
	{
		for(int x = StartX; x < EndX; x++)
		{
			const int Type = GetTile(x, y);
			if(Type == HITBOX_NONE)
				continue;

			// 只检查freeze与death类型
			ColorRGBA RgbaColor;

			if(Type == HITBOX_FREEZE || Type == HITBOX_DFREEZE)
			{
				RgbaColor = Freeze;
			}
			else if(Type == HITBOX_DEATH)
			{
				RgbaColor = ColorRGBA(0.0f, 0.0f, 0.0f, Alpha);
			}
			else
			{
				continue; // 跳过其他类型
			}

			// 设置颜色
			Graphics()->SetColor(RgbaColor);

			// 计算tile边界
			float TileX = x * Scale;
			float TileY = y * Scale;

			// 检查邻居 - 只有当邻居不是相同类型时才绘制边界
			// 这样就能绘制出最外层的线，表示碰撞发生的边界
			bool LeftNeighbor = (GetTile(x - 1, y) == Type);
			bool RightNeighbor = (GetTile(x + 1, y) == Type);
			bool TopNeighbor = (GetTile(x, y - 1) == Type);
			bool BottomNeighbor = (GetTile(x, y + 1) == Type);

			// 绘制边框线（只绘制最外层边界）
			// 当Tee的圆形碰撞体积与这些边界相交时，就会触发效果
			IGraphics::CLineItem aLines[4];
			int NumLines = 0;

			// 上边 - Tee从上方接触此边界时会被freeze
			if(!TopNeighbor)
				aLines[NumLines++] = IGraphics::CLineItem(TileX, TileY, TileX + Scale, TileY);
			// 下边 - Tee从下方接触此边界时会被freeze
			if(!BottomNeighbor)
				aLines[NumLines++] = IGraphics::CLineItem(TileX, TileY + Scale, TileX + Scale, TileY + Scale);
			// 左边 - Tee从左侧接触此边界时会被freeze
			if(!LeftNeighbor)
				aLines[NumLines++] = IGraphics::CLineItem(TileX, TileY, TileX, TileY + Scale);
			// 右边 - Tee从右侧接触此边界时会被freeze
			if(!RightNeighbor)
				aLines[NumLines++] = IGraphics::CLineItem(TileX + Scale, TileY, TileX + Scale, TileY + Scale);

			if(NumLines > 0)
				Graphics()->LinesDraw(aLines, NumLines);
		}
	}

	Graphics()->LinesEnd();
}

void CCollisionHitbox::RenderTeeHitboxes(const CQmHitboxView &View)
{
	Graphics()->TextureClear();
	Graphics()->QuadsBegin();

	const float PointSize = 3.0f;
	const float SampleOffset = CCharacterCore::PhysicalSize() / 3.0f;

	auto IsFreezeTile = [](int Tile) {
		return Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE;
	};

	const auto &Scene = GameClient()->Scene();
	for(const int ClientId : View.m_Tees)
	{
		const float PlayerAlpha = View.m_aPlayerAlpha[ClientId];
		const vec2 Position = Scene.Position(ClientId);
		if(!QmCollision::CanRoundPosition(Position))
			continue;
		if(View.m_Visibility.m_TeeCircle)
			DrawCircleOutline(Position, CCharacterCore::PhysicalSize(), TeeColor(ClientId, PlayerAlpha));

		if(View.m_Visibility.m_TeeCheckPoints)
		{
			// 冻结判定取角色中心所在的地图格。
			const int Index = Collision()->GetPureMapIndex(Position);
			const int Tile = Collision()->GetTileIndex(Index);
			const int FrontTile = Collision()->GetFrontTileIndex(Index);
			const int SwitchTile = Collision()->GetSwitchType(Index);
			const bool FreezeHit = IsFreezeTile(Tile) || IsFreezeTile(FrontTile) || IsFreezeTile(SwitchTile);
			const float FreezeAlpha = FreezeHit ? PlayerAlpha : PlayerAlpha * 0.35f;
			DrawCross(Position, PointSize, FreezeColor(FreezeAlpha));

			// 死亡判定取角色周围的四个采样点。
			const vec2 DeathOffsets[4] = {
				{SampleOffset, SampleOffset},
				{SampleOffset, -SampleOffset},
				{-SampleOffset, SampleOffset},
				{-SampleOffset, -SampleOffset}};
			for(const vec2 &Offset : DeathOffsets)
			{
				const vec2 SamplePos = Position + Offset;
				const bool DeathHit = Collision()->GetCollisionAt(SamplePos.x, SamplePos.y) == TILE_DEATH ||
						      Collision()->GetFrontCollisionAt(SamplePos.x, SamplePos.y) == TILE_DEATH;
				const float DeathAlpha = DeathHit ? PlayerAlpha : PlayerAlpha * 0.35f;
				DrawCross(SamplePos, PointSize, ColorRGBA(0.0f, 0.0f, 0.0f, DeathAlpha));
			}
		}
	}

	Graphics()->QuadsEnd();
}

void CCollisionHitbox::RenderPickupHitboxes(const CQmHitboxView &View)
{
	const float PickupRadius = 14.0f + 6.0f; // pickup phys size + extra collision size
	const ColorRGBA ShieldColor(1.0f, 1.0f, 0.0f, View.m_Alpha);

	const int Ticks = Client()->GameTick(g_Config.m_ClDummy) % Client()->GameTickSpeed();
	const bool BlinkingPickup = (Ticks % 22) < 4;

	Graphics()->TextureClear();
	Graphics()->QuadsBegin();

	for(const auto &Data : GameClient()->SnapshotObjects().Pickups())
	{
		if(!Data.HasValidPosition())
			continue;
		if(Data.m_Type != POWERUP_ARMOR)
			continue;

		if(BlinkingPickup && !View.IsSwitchActive(Data.m_SwitchNumber))
			continue;

		if(Data.m_Pos.x + PickupRadius < View.m_Screen.m_TopLeft.x || Data.m_Pos.x - PickupRadius > View.m_Screen.m_BottomRight.x ||
			Data.m_Pos.y + PickupRadius < View.m_Screen.m_TopLeft.y || Data.m_Pos.y - PickupRadius > View.m_Screen.m_BottomRight.y)
			continue;

		DrawBoxOutline(Data.m_Pos, PickupRadius, ShieldColor);
	}

	Graphics()->QuadsEnd();
}

void CCollisionHitbox::RenderHammerHitboxes(const CQmHitboxView &View)
{
	const auto &Scene = GameClient()->Scene();
	for(const int ClientId : View.m_Hammers)
	{
		CCharacter *pChar = GameClient()->m_PredictedWorld.GetCharacterById(ClientId);
		if(!pChar)
			continue;

		vec2 HitPosition;
		float HitRadius = 0.0f;
		if(!GameClient()->GetPotentialHammerHitArea(pChar, HitPosition, HitRadius))
			continue;
		const vec2 Position = Scene.Position(ClientId);
		const vec2 RenderHitPosition = HitPosition + (Position - pChar->GetPos());
		const float PlayerAlpha = View.m_aPlayerAlpha[ClientId];
		const ColorRGBA HammerColor = WeaponColor(PlayerAlpha);
		DrawLine(Position, RenderHitPosition, HammerColor.WithMultipliedAlpha(0.6f));
		DrawCircleOutline(RenderHitPosition, HitRadius, HammerColor);
		DrawCross(RenderHitPosition, 4.0f, HammerColor);

		// 命中仍在攻击者的预测世界查询。用渲染位置筛选物理候选会漏掉练习和插值中的目标。
		int aTargetIds[MAX_CLIENTS];
		const int NumTargets = GameClient()->FindPotentialHammerHitTargets(pChar, HitPosition, HitRadius, aTargetIds, MAX_CLIENTS);
		for(int TargetIndex = 0; TargetIndex < NumTargets; ++TargetIndex)
		{
			const int TargetId = aTargetIds[TargetIndex];
			CCharacter *pTarget = GameClient()->m_PredictedWorld.GetCharacterById(TargetId);
			if(!pTarget || !View.IsOnScreen(Scene.Position(TargetId), CCharacterCore::PhysicalSize()))
				continue;
			DrawCircleOutline(Scene.Position(TargetId), CCharacterCore::PhysicalSize(), ColorRGBA(1.0f, 0.25f, 0.25f, PlayerAlpha));
		}
	}
}

void CCollisionHitbox::RenderProjectileHitboxes(const CQmHitboxView &View)
{
	const float Alpha = View.m_Alpha;
	static constexpr float ExplosionRadius = 135.0f;
	static constexpr float ExplosionInnerRadius = 48.0f;

	for(const auto &Data : GameClient()->SnapshotObjects().Projectiles())
	{
		const bool FreezeActive = View.IsSwitchActive(Data.m_SwitchNumber);
		const SQmProjectileHitboxDisplay Display = ResolveQmProjectileHitboxDisplay(Data, View.m_Visibility.m_ProjectilesAndLasers, View.m_Visibility.m_FreezeProjectilesAndLasers, FreezeActive);
		if(!Display.m_ShowTrail && Display.m_FreezeRadius <= 0.0f)
			continue;
		if(Data.m_ExtraInfo && Data.m_Owner >= 0 && !View.ShouldRenderClient(Data.m_Owner))
			continue;

		const bool IsOtherTeam = Data.m_ExtraInfo && Data.m_Owner >= 0 && GameClient()->IsOtherTeam(Data.m_Owner);
		vec2 Position;
		vec2 PreviousPosition;
		if(!GetProjectileRenderPosition(Data, IsOtherTeam, Position, PreviousPosition))
			continue;
		if(!View.IsLineOnScreen(PreviousPosition, Position, ExplosionRadius))
			continue;

		const float ProjectileAlpha = IsOtherTeam ? Alpha * (g_Config.m_ClShowOthersAlpha / 100.0f) : Alpha;
		if(ProjectileAlpha <= 0.0f)
			continue;

		if(Display.m_ShowTrail)
		{
			const ColorRGBA ProjectileColor = WeaponColor(ProjectileAlpha * 0.85f);
			DrawLine(PreviousPosition, Position, ProjectileColor);
			DrawCross(Position, 4.0f, ProjectileColor);
		}
		if(Display.m_FreezeRadius > 0.0f)
			DrawCircleOutline(Position, Display.m_FreezeRadius, FreezeColor(ProjectileAlpha));

		if(Display.m_ShowExplosion)
		{
			DrawCircleOutline(Position, ExplosionRadius, WeaponColor(ProjectileAlpha * 0.65f));
			DrawCircleOutline(Position, ExplosionInnerRadius, WeaponColor(ProjectileAlpha));
		}
	}
}

void CCollisionHitbox::RenderLaserHitboxes(const CQmHitboxView &View)
{
	const float Alpha = View.m_Alpha;

	const auto IsFreezeLaser = [](const CLaserData &Data) {
		return Data.m_Type == LASERTYPE_FREEZE ||
		       ((Data.m_Type == LASERTYPE_GUN || Data.m_Type == LASERTYPE_PLASMA) &&
			       (Data.m_Subtype == LASERGUNTYPE_FREEZE || Data.m_Subtype == LASERGUNTYPE_EXPFREEZE));
	};

	for(const auto &Data : GameClient()->SnapshotObjects().Lasers())
	{
		if(!Data.HasValidPositions())
			continue;
		if(Data.m_ExtraInfo && Data.m_Owner >= 0 && !View.ShouldRenderClient(Data.m_Owner))
			continue;

		const bool FreezeLaser = IsFreezeLaser(Data);
		if(!View.m_Visibility.ShowLaser(FreezeLaser))
			continue;
		if(!View.IsSwitchActive(Data.m_SwitchNumber))
			continue;

		const float ScreenMargin = FreezeLaser ? CCharacterCore::PhysicalSize() : 16.0f;
		if(!View.IsLineOnScreen(Data.m_From, Data.m_To, ScreenMargin))
			continue;

		float LaserAlpha = Alpha;
		if(Data.m_ExtraInfo && Data.m_Owner >= 0)
		{
			if(GameClient()->IsOtherTeam(Data.m_Owner))
				LaserAlpha *= g_Config.m_ClShowOthersAlpha / 100.0f;
		}
		if(LaserAlpha <= 0.0f)
			continue;

		const ColorRGBA LaserColor = FreezeLaser ? FreezeColor(LaserAlpha) : WeaponColor(LaserAlpha);
		DrawLine(Data.m_From, Data.m_To, LaserColor);
		if(FreezeLaser)
		{
			// 冻结光束实际按角色半径命中，显示为沿光束扫掠的胶囊体积。
			DrawCapsuleOutline(Data.m_From, Data.m_To, CCharacterCore::PhysicalSize(), LaserColor.WithMultipliedAlpha(0.85f));
		}
		DrawCircleOutline(Data.m_From, 5.0f, LaserColor.WithMultipliedAlpha(0.7f));
		DrawCircleOutline(Data.m_To, 7.0f, LaserColor);
	}
}

void CCollisionHitbox::RenderHookHitboxes(const CQmHitboxView &View)
{
	const auto &Scene = GameClient()->Scene();
	for(const int ClientId : View.m_Hooks)
	{
		const auto &Frame = Scene.Character(ClientId);
		const auto HookPosition = GameClient()->m_Players.GetHookRenderPosition(Frame.m_Prev, Frame.m_Cur, ClientId);
		const vec2 StartPosition = Scene.Position(ClientId);
		if(!HookPosition || !View.IsLineOnScreen(StartPosition, *HookPosition, CCharacterCore::PhysicalSize()))
			continue;

		const float HookAlpha = View.m_aPlayerAlpha[ClientId];
		const ColorRGBA HookColor = WeaponColor(HookAlpha * 0.8f);
		DrawLine(StartPosition, *HookPosition, HookColor);
		DrawCircleOutline(*HookPosition, 6.0f, HookColor);

		if(Frame.m_Cur.m_HookedPlayer != -1 && View.IsOnScreen(*HookPosition, CCharacterCore::PhysicalSize()))
			DrawCircleOutline(*HookPosition, CCharacterCore::PhysicalSize(), ColorRGBA(1.0f, 0.55f, 0.1f, HookAlpha));
	}
}

void CCollisionHitbox::RenderWeaponHitboxes(const CQmHitboxView &View)
{
	Graphics()->TextureClear();
	Graphics()->QuadsBegin();
	if(!View.m_Hammers.empty())
		RenderHammerHitboxes(View);
	if(View.m_Visibility.m_ProjectilesAndLasers || View.m_Visibility.m_FreezeProjectilesAndLasers)
	{
		RenderProjectileHitboxes(View);
		RenderLaserHitboxes(View);
	}
	if(!View.m_Hooks.empty())
		RenderHookHitboxes(View);
	Graphics()->QuadsEnd();
}

void CCollisionHitbox::OnRender()
{
	const auto State = Client()->State();
	if(State != IClient::STATE_ONLINE && State != IClient::STATE_DEMOPLAYBACK)
	{
		// 进服资源准备期间仍处于加载状态，保留已生成的缓存。
		if(State == IClient::STATE_OFFLINE && m_MapPreparation.HasWork())
			OnMapLoad();
		return;
	}

#if defined(CONF_VIDEORECORDER)
	// 回放/导出跟随回放显示配置，普通录制跟随 cl_video_showhud，避免碰撞箱被一起录进视频。
	if(IVideo::Current() && !qm_demo_display::Resolve(g_Config, State == IClient::STATE_DEMOPLAYBACK || GameClient()->ReplaySessionStatus().ViewMode(), true).m_Hud)
		return;
#endif

	if(!HitboxModeEnabled() && !g_Config.m_QmShowCollisionHitbox)
	{
		if(m_MapPreparation.HasWork())
			OnMapLoad();
		return;
	}

	const bool Fng = GameClient()->IsFngServer();
	const auto Visibility = ResolveQmCollisionHitboxVisibility(g_Config, GameClient()->ReplaySessionStatus().ViewMode(), Fng);
	if(Fng && !Visibility.m_MapBorders && !Visibility.m_ShieldPickups)
		return;
	const bool MapBordersReady = Visibility.m_MapBorders &&
				     m_MapPreparation.Advance(Graphics()->ScreenRefreshRate(), [this] { return PrepareMap(); });
	const float Alpha = HitboxAlpha();
	if(Alpha <= 0.0f)
		return;
	float SavedScreenX0, SavedScreenY0, SavedScreenX1, SavedScreenY1;
	Graphics()->GetScreen(&SavedScreenX0, &SavedScreenY0, &SavedScreenX1, &SavedScreenY1);
	float aPoints[4];
	Graphics()->MapScreenToWorld(
		GameClient()->m_Camera.m_Center.x,
		GameClient()->m_Camera.m_Center.y,
		100.0f, 100.0f, 100.0f,
		0.0f, 0.0f,
		Graphics()->GameScreenAspect(), GameClient()->m_Camera.m_Zoom, aPoints);
	const int Width = Graphics()->ScreenWidth();
	const int Height = Graphics()->ScreenHeight();
	if(Width <= 0 || Height <= 0)
		return;
	m_WorldUnitsPerPixel = std::max((aPoints[2] - aPoints[0]) / Width, (aPoints[3] - aPoints[1]) / Height);
	if(m_WorldUnitsPerPixel <= 0.0f || !std::isfinite(m_WorldUnitsPerPixel))
		return;

	Graphics()->MapScreen(aPoints[0], aPoints[1], aPoints[2], aPoints[3]);

	CQmHitboxView View(Graphics()->GetScreen(), Visibility, Alpha, HitboxModeEnabled() ? g_Config.m_QmHitboxPlayerScope : 2,
		GameClient()->m_aLocalIds[g_Config.m_ClDummy], GameClient()->m_aLocalIds[!g_Config.m_ClDummy]);
	if(Visibility.m_TeeCircle || Visibility.m_TeeCheckPoints || Visibility.m_HammerAndHook)
	{
		const auto &Scene = GameClient()->Scene();
		// 只要求当前快照角色有效，不要求有上一帧玩家信息。发布前沿用原始快照筛选。
		for(const int Id : Scene.PositionCandidates(!Scene.HasRelations()))
		{
			const auto &Player = GameClient()->m_aClients[Id];
			if(!GameClient()->m_Snap.m_aCharacters[Id].m_Active || !Player.m_Active || Player.m_Team < 0)
				continue;
			View.AddPlayer(Id, Scene.Position(Id), Visibility.m_HammerAndHook && Scene.Character(Id).m_Cur.m_HookState > 0,
				[this](int ClientId) { return GameClient()->OtherTeamAlpha(ClientId); });
		}
	}

	if(Visibility.m_ShieldPickups || Visibility.m_ProjectilesAndLasers || Visibility.m_FreezeProjectilesAndLasers)
		View.SetSwitchers(GameClient()->PlayableSwitchers(), GameClient()->SwitchStateTeam(), GameClient()->IsLocalCharSuper());

	if(MapBordersReady)
		RenderTileHitboxes(View);

	if(!View.m_Tees.empty())
		RenderTeeHitboxes(View);

	if(Visibility.m_ShieldPickups)
		RenderPickupHitboxes(View);

	if(!View.m_Hammers.empty() || !View.m_Hooks.empty() || Visibility.m_ProjectilesAndLasers || Visibility.m_FreezeProjectilesAndLasers)
		RenderWeaponHitboxes(View);

	Graphics()->MapScreen(SavedScreenX0, SavedScreenY0, SavedScreenX1, SavedScreenY1);
}
