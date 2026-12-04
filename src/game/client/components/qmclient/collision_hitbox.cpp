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

bool CCollisionHitbox::ShouldRenderClient(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	if(!HitboxModeEnabled())
		return true;

	const int Scope = std::clamp(g_Config.m_QmHitboxPlayerScope, 0, 2);
	if(Scope == 2)
		return true;

	const int ActiveLocalId = GameClient()->m_aLocalIds[g_Config.m_ClDummy];
	if(Scope == 0)
		return ClientId == ActiveLocalId;

	return ClientId == GameClient()->m_aLocalIds[0] || ClientId == GameClient()->m_aLocalIds[1];
}

bool CCollisionHitbox::IsOnScreen(vec2 Position, float Margin) const
{
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	return Position.x >= ScreenX0 - Margin && Position.x <= ScreenX1 + Margin &&
	       Position.y >= ScreenY0 - Margin && Position.y <= ScreenY1 + Margin;
}

bool CCollisionHitbox::IsLineOnScreen(vec2 From, vec2 To, float Margin) const
{
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const float MinX = std::min(From.x, To.x);
	const float MaxX = std::max(From.x, To.x);
	const float MinY = std::min(From.y, To.y);
	const float MaxY = std::max(From.y, To.y);
	return MaxX >= ScreenX0 - Margin && MinX <= ScreenX1 + Margin &&
	       MaxY >= ScreenY0 - Margin && MinY <= ScreenY1 + Margin;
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

bool CCollisionHitbox::GetProjectileRenderPosition(const CProjectileData &Projectile, vec2 &Position, vec2 &PreviousPosition) const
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

	const bool IsOtherTeam = Projectile.m_ExtraInfo && Projectile.m_Owner >= 0 && GameClient()->IsOtherTeam(Projectile.m_Owner);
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
	m_MapDataSize = {0, 0};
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

		// 容量随当前地图调整，换大图时也先释放旧缓冲，避免同时持有两份缓存。
		if(NumTiles != m_vMapData.size())
			std::vector<int>().swap(m_vMapData);
		if(NumTiles == 0)
			return;
		m_vMapData.resize(NumTiles);

		// 碰撞系统按游戏层宽高索引两层，前景层加载失败时只使用游戏层。
		const CTile *pFrontTiles = pCollision->FrontLayer();
		for(size_t Index = 0; Index < NumTiles; ++Index)
		{
			const auto GameType = HitboxTileType(pGameTiles[Index].m_Index);
			m_vMapData[Index] = pFrontTiles ? std::max(GameType, HitboxTileType(pFrontTiles[Index].m_Index)) : GameType;
		}
		m_MapDataSize = MapSize;
	}
	catch(...)
	{
		// 可选缓存准备失败时释放存储，连接继续初始化。
		std::vector<int>().swap(m_vMapData);
	}
}

void CCollisionHitbox::RenderTileHitboxes()
{
	if(m_vMapData.empty())
		return;

	const float Scale = 32.0f;
	const float Alpha = HitboxAlpha();
	if(Alpha <= 0.0f)
		return;

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);

	const auto Range = QmCalcHitboxTileRange(vec2(ScreenX0, ScreenY0), vec2(ScreenX1, ScreenY1), ivec2(Graphics()->ScreenWidth(), Graphics()->ScreenHeight()), m_MapDataSize);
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
				RgbaColor = FreezeColor(Alpha);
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

void CCollisionHitbox::RenderTeeHitboxes(const SQmCollisionHitboxVisibility &Visibility)
{
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);

	const float Alpha = HitboxAlpha();
	if(Alpha <= 0.0f)
		return;

	Graphics()->TextureClear();
	Graphics()->QuadsBegin();

	const float PointSize = 3.0f;
	const float SampleOffset = CCharacterCore::PhysicalSize() / 3.0f;

	auto IsFreezeTile = [](int Tile) {
		return Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE;
	};

	for(const auto &Player : GameClient()->m_aClients)
	{
		const int ClientId = Player.ClientId();
		const auto &Char = GameClient()->m_Snap.m_aCharacters[ClientId];
		if(!Char.m_Active || !Player.m_Active)
			continue;
		if(Player.m_Team < 0)
			continue;
		if(!ShouldRenderClient(ClientId))
			continue;

		// 检查是否在屏幕范围内
		if(!(Player.m_RenderPos.x >= ScreenX0 && Player.m_RenderPos.x <= ScreenX1 &&
			   Player.m_RenderPos.y >= ScreenY0 && Player.m_RenderPos.y <= ScreenY1))
			continue;

		float PlayerAlpha = Alpha;
		if(GameClient()->IsOtherTeam(ClientId))
			PlayerAlpha *= (float)g_Config.m_ClShowOthersAlpha / 100.0f;

		if(PlayerAlpha <= 0.0f)
			continue;

		vec2 Position = Player.m_RenderPos;
		if(!QmCollision::CanRoundPosition(Position))
			continue;
		if(Visibility.m_TeeCircle)
			DrawCircleOutline(Position, CCharacterCore::PhysicalSize(), TeeColor(ClientId, PlayerAlpha));

		if(Visibility.m_TeeCheckPoints)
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

void CCollisionHitbox::RenderPickupHitboxes()
{
	const float Alpha = HitboxAlpha();
	if(Alpha <= 0.0f)
		return;

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);

	const float PickupRadius = 14.0f + 6.0f; // pickup phys size + extra collision size
	const ColorRGBA ShieldColor(1.0f, 1.0f, 0.0f, Alpha);

	const bool IsSuper = GameClient()->IsLocalCharSuper();
	const int PlayableSwitcherTeam = GameClient()->SwitchStateTeam();
	auto &aSwitchers = GameClient()->PlayableSwitchers();
	const int Ticks = Client()->GameTick(g_Config.m_ClDummy) % Client()->GameTickSpeed();
	const bool BlinkingPickup = (Ticks % 22) < 4;

	Graphics()->TextureClear();
	Graphics()->QuadsBegin();

	for(const CSnapEntities &Ent : GameClient()->SnapEntities())
	{
		const IClient::CSnapItem Item = Ent.m_Item;
		if(Item.m_Type != NETOBJTYPE_PICKUP && Item.m_Type != NETOBJTYPE_DDNETPICKUP)
			continue;

		const CPickupData Data = ExtractPickupInfo(Item.m_Type, Item.m_pData, Ent.m_pDataEx);
		if(!Data.HasValidPosition())
			continue;
		if(Data.m_Type != POWERUP_ARMOR)
			continue;

		const bool Inactive = !IsSuper && Data.m_SwitchNumber > 0 && Data.m_SwitchNumber < (int)aSwitchers.size() &&
				      !aSwitchers[Data.m_SwitchNumber].m_aStatus[PlayableSwitcherTeam];
		if(Inactive && BlinkingPickup)
			continue;

		if(Data.m_Pos.x + PickupRadius < ScreenX0 || Data.m_Pos.x - PickupRadius > ScreenX1 ||
			Data.m_Pos.y + PickupRadius < ScreenY0 || Data.m_Pos.y - PickupRadius > ScreenY1)
			continue;

		DrawBoxOutline(Data.m_Pos, PickupRadius, ShieldColor);
	}

	Graphics()->QuadsEnd();
}

void CCollisionHitbox::RenderHammerHitboxes()
{
	const float Alpha = HitboxAlpha();
	for(const auto &Player : GameClient()->m_aClients)
	{
		const int ClientId = Player.ClientId();
		const auto &Char = GameClient()->m_Snap.m_aCharacters[ClientId];
		if(!Char.m_Active || !Player.m_Active || Player.m_Team < 0)
			continue;
		if(!ShouldRenderClient(ClientId))
			continue;

		CCharacter *pChar = GameClient()->m_PredictedWorld.GetCharacterById(ClientId);
		if(!pChar || !IsOnScreen(Player.m_RenderPos, 128.0f))
			continue;

		const vec2 RenderDelta = Player.m_RenderPos - pChar->GetPos();
		vec2 HitPosition;
		float HitRadius = 0.0f;
		if(!GameClient()->GetPotentialHammerHitArea(pChar, HitPosition, HitRadius))
			continue;
		const vec2 RenderHitPosition = HitPosition + RenderDelta;

		float PlayerAlpha = Alpha;
		if(GameClient()->IsOtherTeam(ClientId))
			PlayerAlpha *= g_Config.m_ClShowOthersAlpha / 100.0f;
		if(PlayerAlpha <= 0.0f)
			continue;

		const ColorRGBA HammerColor = WeaponColor(PlayerAlpha);
		DrawLine(Player.m_RenderPos, RenderHitPosition, HammerColor.WithMultipliedAlpha(0.6f));
		DrawCircleOutline(RenderHitPosition, HitRadius, HammerColor);
		DrawCross(RenderHitPosition, 4.0f, HammerColor);

		int aTargetIds[MAX_CLIENTS];
		const int NumTargets = GameClient()->FindPotentialHammerHitTargets(pChar, HitPosition, HitRadius, aTargetIds, MAX_CLIENTS);
		for(int TargetIndex = 0; TargetIndex < NumTargets; ++TargetIndex)
		{
			const int TargetId = aTargetIds[TargetIndex];
			CCharacter *pTarget = GameClient()->m_PredictedWorld.GetCharacterById(TargetId);
			if(!pTarget || !IsOnScreen(GameClient()->m_aClients[TargetId].m_RenderPos, CCharacterCore::PhysicalSize()))
				continue;
			DrawCircleOutline(GameClient()->m_aClients[TargetId].m_RenderPos, CCharacterCore::PhysicalSize(), ColorRGBA(1.0f, 0.25f, 0.25f, PlayerAlpha));
		}
	}
}

void CCollisionHitbox::RenderProjectileHitboxes(const SQmCollisionHitboxVisibility &Visibility)
{
	const float Alpha = HitboxAlpha();
	static constexpr float ExplosionRadius = 135.0f;
	static constexpr float ExplosionInnerRadius = 48.0f;
	const auto &aSwitchers = GameClient()->PlayableSwitchers();
	const int PlayableSwitcherTeam = std::clamp(GameClient()->SwitchStateTeam(), 0, NUM_DDRACE_TEAMS - 1);
	const bool IsSuper = GameClient()->IsLocalCharSuper();

	for(const CSnapEntities &Ent : GameClient()->SnapEntities())
	{
		const IClient::CSnapItem Item = Ent.m_Item;
		if(Item.m_Type != NETOBJTYPE_PROJECTILE && Item.m_Type != NETOBJTYPE_DDRACEPROJECTILE && Item.m_Type != NETOBJTYPE_DDNETPROJECTILE)
			continue;

		const CProjectileData Data = ExtractProjectileInfo(Item.m_Type, Item.m_pData, &GameClient()->m_GameWorld, Ent.m_pDataEx);
		const bool FreezeActive = IsSuper || Data.m_SwitchNumber <= 0 || Data.m_SwitchNumber >= (int)aSwitchers.size() || aSwitchers[Data.m_SwitchNumber].m_aStatus[PlayableSwitcherTeam];
		const SQmProjectileHitboxDisplay Display = ResolveQmProjectileHitboxDisplay(Data, Visibility.m_ProjectilesAndLasers, Visibility.m_FreezeProjectilesAndLasers, FreezeActive);
		if(!Display.m_ShowTrail && Display.m_FreezeRadius <= 0.0f)
			continue;
		if(Data.m_ExtraInfo && Data.m_Owner >= 0 && !ShouldRenderClient(Data.m_Owner))
			continue;

		vec2 Position;
		vec2 PreviousPosition;
		if(!GetProjectileRenderPosition(Data, Position, PreviousPosition))
			continue;
		if(!IsLineOnScreen(PreviousPosition, Position, ExplosionRadius))
			continue;

		float ProjectileAlpha = Alpha;
		if(Data.m_ExtraInfo && Data.m_Owner >= 0)
		{
			if(GameClient()->IsOtherTeam(Data.m_Owner))
				ProjectileAlpha *= g_Config.m_ClShowOthersAlpha / 100.0f;
		}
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

void CCollisionHitbox::RenderLaserHitboxes(const SQmCollisionHitboxVisibility &Visibility)
{
	const float Alpha = HitboxAlpha();
	if(Alpha <= 0.0f)
		return;

	const auto &aSwitchers = GameClient()->PlayableSwitchers();
	const int PlayableSwitcherTeam = std::clamp(GameClient()->SwitchStateTeam(), 0, NUM_DDRACE_TEAMS - 1);
	const bool IsSuper = GameClient()->IsLocalCharSuper();
	const auto IsFreezeLaser = [](const CLaserData &Data) {
		return Data.m_Type == LASERTYPE_FREEZE ||
		       ((Data.m_Type == LASERTYPE_GUN || Data.m_Type == LASERTYPE_PLASMA) &&
			       (Data.m_Subtype == LASERGUNTYPE_FREEZE || Data.m_Subtype == LASERGUNTYPE_EXPFREEZE));
	};

	for(const CSnapEntities &Ent : GameClient()->SnapEntities())
	{
		const IClient::CSnapItem Item = Ent.m_Item;
		if(Item.m_Type != NETOBJTYPE_LASER && Item.m_Type != NETOBJTYPE_DDNETLASER)
			continue;

		const CLaserData Data = ExtractLaserInfo(Item.m_Type, Item.m_pData, &GameClient()->m_GameWorld, Ent.m_pDataEx);
		if(!Data.HasValidPositions())
			continue;
		if(Data.m_ExtraInfo && Data.m_Owner >= 0 && !ShouldRenderClient(Data.m_Owner))
			continue;

		const bool FreezeLaser = IsFreezeLaser(Data);
		if(!Visibility.ShowLaser(FreezeLaser))
			continue;
		if(Data.m_SwitchNumber > 0 && Data.m_SwitchNumber < (int)aSwitchers.size() && !IsSuper && !aSwitchers[Data.m_SwitchNumber].m_aStatus[PlayableSwitcherTeam])
			continue;

		const float ScreenMargin = FreezeLaser ? CCharacterCore::PhysicalSize() : 16.0f;
		if(!IsLineOnScreen(Data.m_From, Data.m_To, ScreenMargin))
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

void CCollisionHitbox::RenderHookHitboxes()
{
	const float Alpha = HitboxAlpha();
	for(const auto &Player : GameClient()->m_aClients)
	{
		const int ClientId = Player.ClientId();
		const auto &Char = GameClient()->m_Snap.m_aCharacters[ClientId];
		if(!Char.m_Active || !Player.m_Active || Player.m_Team < 0)
			continue;
		if(!ShouldRenderClient(ClientId))
			continue;

		CCharacter *pChar = GameClient()->m_PredictedWorld.GetCharacterById(ClientId);
		if(!pChar)
			continue;

		const CCharacterCore *pCore = pChar->Core();
		if(!pCore || pCore->m_HookState <= HOOK_IDLE)
			continue;

		const vec2 RenderDelta = Player.m_RenderPos - pChar->GetPos();
		const vec2 StartPosition = Player.m_RenderPos;
		const vec2 HookPosition = pCore->m_HookPos + RenderDelta;
		if(!IsLineOnScreen(StartPosition, HookPosition, CCharacterCore::PhysicalSize()))
			continue;

		float HookAlpha = Alpha;
		if(GameClient()->IsOtherTeam(ClientId))
			HookAlpha *= g_Config.m_ClShowOthersAlpha / 100.0f;
		if(HookAlpha <= 0.0f)
			continue;

		const ColorRGBA HookColor = WeaponColor(HookAlpha * 0.8f);
		DrawLine(StartPosition, HookPosition, HookColor);
		DrawCircleOutline(HookPosition, 6.0f, HookColor);

		const int HookedClientId = pCore->HookedPlayer();
		if(HookedClientId >= 0 && HookedClientId < MAX_CLIENTS)
		{
			CCharacter *pHookedChar = GameClient()->m_PredictedWorld.GetCharacterById(HookedClientId);
			if(pHookedChar && IsOnScreen(GameClient()->m_aClients[HookedClientId].m_RenderPos, CCharacterCore::PhysicalSize()))
				DrawCircleOutline(GameClient()->m_aClients[HookedClientId].m_RenderPos, CCharacterCore::PhysicalSize(), ColorRGBA(1.0f, 0.55f, 0.1f, HookAlpha));
		}
	}
}

void CCollisionHitbox::RenderWeaponHitboxes(const SQmCollisionHitboxVisibility &Visibility)
{
	const float Alpha = HitboxAlpha();
	if(Alpha <= 0.0f)
		return;

	Graphics()->TextureClear();
	Graphics()->QuadsBegin();
	if(Visibility.m_HammerAndHook)
		RenderHammerHitboxes();
	if(Visibility.m_ProjectilesAndLasers || Visibility.m_FreezeProjectilesAndLasers)
	{
		RenderProjectileHitboxes(Visibility);
		RenderLaserHitboxes(Visibility);
	}
	if(Visibility.m_HammerAndHook)
		RenderHookHitboxes();
	Graphics()->QuadsEnd();
}

void CCollisionHitbox::OnRender()
{
	const auto State = Client()->State();
	if(State != IClient::STATE_ONLINE && State != IClient::STATE_DEMOPLAYBACK)
	{
		// 进服资源准备期间仍处于加载状态，保留已生成的缓存。
		if(State == IClient::STATE_OFFLINE && !m_vMapData.empty())
		{
			m_MapDataSize = {0, 0};
			std::vector<int>().swap(m_vMapData);
		}
		return;
	}

#if defined(CONF_VIDEORECORDER)
	// 回放/导出跟随回放显示配置，普通录制跟随 cl_video_showhud，避免碰撞箱被一起录进视频。
	if(IVideo::Current() && !qm_demo_display::Resolve(g_Config, State == IClient::STATE_DEMOPLAYBACK || GameClient()->ReplaySessionStatus().ViewMode(), true).m_Hud)
		return;
#endif

	if(!HitboxModeEnabled() && !g_Config.m_QmShowCollisionHitbox)
		return;

	const auto Visibility = ResolveQmCollisionHitboxVisibility(g_Config, GameClient()->ReplaySessionStatus().ViewMode());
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

	if(Visibility.m_MapBorders)
		RenderTileHitboxes();

	if(Visibility.m_TeeCircle || Visibility.m_TeeCheckPoints)
		RenderTeeHitboxes(Visibility);

	if(Visibility.m_ShieldPickups)
		RenderPickupHitboxes();

	if(Visibility.m_HammerAndHook || Visibility.m_ProjectilesAndLasers || Visibility.m_FreezeProjectilesAndLasers)
		RenderWeaponHitboxes(Visibility);

	Graphics()->MapScreen(SavedScreenX0, SavedScreenY0, SavedScreenX1, SavedScreenY1);
}
