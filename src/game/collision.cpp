/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include <antibot/antibot_data.h>

#include <base/math.h>
#include <base/system.h>
#include <base/vmath.h>

#include <engine/map.h>
#include <engine/shared/config.h>

#include <game/collision.h>
#include <game/layers.h>
#include <game/mapitems.h>
#include <game/qm_axiom_quad_collision.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

template<typename TTile>
static TTile *ReadTileLayer(IMap &Map, int DataIndex, int TileCount)
{
	if(TileCount > Map.GetDataSize(DataIndex) / static_cast<int>(sizeof(TTile)))
		return nullptr;
	return static_cast<TTile *>(Map.GetData(DataIndex));
}

static bool IsValidTileIndex(int Index, int Width, int Height)
{
	return Width > 0 && Height > 0 && Index >= 0 && Index < Width * Height;
}

static bool IsValidTileCoord(int Nx, int Ny, int Width, int Height)
{
	return Width > 0 && Height > 0 && Nx >= 0 && Ny >= 0 && Nx < Width && Ny < Height;
}

vec2 ClampVel(int MoveRestriction, vec2 Vel)
{
	if(Vel.x > 0 && (MoveRestriction & CANTMOVE_RIGHT))
	{
		Vel.x = 0;
	}
	if(Vel.x < 0 && (MoveRestriction & CANTMOVE_LEFT))
	{
		Vel.x = 0;
	}
	if(Vel.y > 0 && (MoveRestriction & CANTMOVE_DOWN))
	{
		Vel.y = 0;
	}
	if(Vel.y < 0 && (MoveRestriction & CANTMOVE_UP))
	{
		Vel.y = 0;
	}
	return Vel;
}

CCollision::CCollision()
{
	m_pDoor = nullptr;
	Unload();
}

CCollision::~CCollision()
{
	Unload();
}

void CCollision::Init(class CLayers *pLayers)
try
{
	Unload();

	m_pLayers = pLayers;
	if(!m_pLayers || !m_pLayers->Map() || !m_pLayers->GameLayer())
	{
		Unload();
		return;
	}

	m_Width = m_pLayers->GameLayer()->m_Width;
	m_Height = m_pLayers->GameLayer()->m_Height;
	if(m_Width <= 0 || m_Height <= 0)
	{
		Unload();
		return;
	}

	const int64_t TileCount64 = static_cast<int64_t>(m_Width) * m_Height;
	if(TileCount64 > std::numeric_limits<int>::max())
	{
		Unload();
		return;
	}
	const int TileCount = static_cast<int>(TileCount64);

	IMap &Map = *m_pLayers->Map();
	m_pTiles = ReadTileLayer<CTile>(Map, m_pLayers->GameLayer()->m_Data, TileCount);
	if(!m_pTiles)
	{
		Unload();
		return;
	}

	if(m_pLayers->TeleLayer())
		m_pTele = ReadTileLayer<CTeleTile>(Map, m_pLayers->TeleLayer()->m_Tele, TileCount);
	if(m_pLayers->SpeedupLayer())
		m_pSpeedup = ReadTileLayer<CSpeedupTile>(Map, m_pLayers->SpeedupLayer()->m_Speedup, TileCount);
	if(m_pLayers->SwitchLayer())
		m_pSwitch = ReadTileLayer<CSwitchTile>(Map, m_pLayers->SwitchLayer()->m_Switch, TileCount);
	if(m_pLayers->TuneLayer())
		m_pTune = ReadTileLayer<CTuneTile>(Map, m_pLayers->TuneLayer()->m_Tune, TileCount);
	if(m_pLayers->FrontLayer())
		m_pFront = ReadTileLayer<CTile>(Map, m_pLayers->FrontLayer()->m_Front, TileCount);

	if(m_pTele)
	{
		for(int i = 0; i < TileCount; i++)
		{
			const unsigned char Number = m_pTele[i].m_Number;
			const unsigned char Type = m_pTele[i].m_Type;
			if(Number && Type)
			{
				const vec2 TelePos = vec2(i % m_Width * 32.0f + 16.0f, i / m_Width * 32.0f + 16.0f);
				if(Type == TILE_TELEIN)
				{
					m_TeleIns[Number - 1].push_back(TelePos);
				}
				else if(Type == TILE_TELEOUT)
				{
					m_TeleOuts[Number - 1].push_back(TelePos);
				}
				else if(Type == TILE_TELECHECKOUT)
				{
					m_TeleCheckOuts[Number - 1].push_back(TelePos);
				}
				else
				{
					m_TeleOthers[Number - 1].push_back(TelePos);
					if(Type == TILE_TELEINHOOK)
						m_HasHookTeleIns = true;
				}
			}
		}
	}

	if(m_pLayers->SwitchLayer())
		m_pDoor = new CDoorTile[TileCount]{};

	if(m_pSwitch)
	{
		for(int i = 0; i < TileCount; i++)
		{
			if(m_pSwitch[i].m_Number > m_HighestSwitchNumber)
			{
				m_HighestSwitchNumber = m_pSwitch[i].m_Number;
			}

			m_pDoor[i].m_Number = m_pSwitch[i].m_Number;

			const unsigned char Index = m_pSwitch[i].m_Type;
			if(Index <= TILE_NPH_ENABLE)
			{
				if((Index >= TILE_JUMP && Index <= TILE_SUBTRACT_TIME) ||
					Index == TILE_ALLOW_TELE_GUN ||
					Index == TILE_ALLOW_BLUE_TELE_GUN)
				{
					m_pSwitch[i].m_Type = Index;
				}
				else
				{
					m_pSwitch[i].m_Type = 0;
				}
			}
		}
	}
}
catch(...)
{
	// 先清理部分初始化的状态，再把失败交给调用方。
	Unload();
	throw;
}

void CCollision::AdoptPrepared(CCollision &&Prepared, CLayers *pLayers)
{
	Unload();
	if(!Prepared.m_pTiles)
		return;
	// 地图解析器移交文件后，缓存块地址不变。图层接口则换为客户端长期持有的实例。
	m_pLayers = pLayers;
	m_Width = Prepared.m_Width;
	m_Height = Prepared.m_Height;
	m_pTiles = Prepared.m_pTiles;
	m_pTele = Prepared.m_pTele;
	m_pSpeedup = Prepared.m_pSpeedup;
	m_pFront = Prepared.m_pFront;
	m_pSwitch = Prepared.m_pSwitch;
	m_pTune = Prepared.m_pTune;
	m_pDoor = std::exchange(Prepared.m_pDoor, nullptr);
	m_HighestSwitchNumber = Prepared.m_HighestSwitchNumber;
	m_HasHookTeleIns = Prepared.m_HasHookTeleIns;
	m_TeleIns = std::move(Prepared.m_TeleIns);
	m_TeleOuts = std::move(Prepared.m_TeleOuts);
	m_TeleCheckOuts = std::move(Prepared.m_TeleCheckOuts);
	m_TeleOthers = std::move(Prepared.m_TeleOthers);
}

void CCollision::Unload()
{
	m_pQmAxiomQuads.reset();
	m_QmAxiomQuadFailed = false;
	m_QmAxiomRoundStartTick = 0;
	m_QmAxiomQuadTime = 0;
	m_pTiles = nullptr;
	m_Width = 0;
	m_Height = 0;
	m_pLayers = nullptr;

	m_HighestSwitchNumber = 0;
	m_HasHookTeleIns = false;

	m_TeleIns.clear();
	m_TeleOuts.clear();
	m_TeleCheckOuts.clear();
	m_TeleOthers.clear();

	m_pTele = nullptr;
	m_pSpeedup = nullptr;
	m_pFront = nullptr;
	m_pSwitch = nullptr;
	m_pTune = nullptr;
	delete[] m_pDoor;
	m_pDoor = nullptr;
}

void CCollision::SetQmAxiomQuadCollision(bool Enabled)
{
	if(!Enabled)
	{
		m_pQmAxiomQuads.reset();
		m_QmAxiomQuadFailed = false;
		return;
	}
	if(m_pQmAxiomQuads || m_QmAxiomQuadFailed || !m_pLayers)
		return;

	try
	{
		auto pQuads = std::make_unique<CQmAxiomQuadCollision>();
		pQuads->Init(m_pLayers);
		pQuads->SetTime(m_QmAxiomQuadTime);
		m_pQmAxiomQuads = std::move(pQuads);
		return;
	}
	catch(const std::bad_alloc &)
	{
	}
	catch(const std::length_error &)
	{
	}
	m_QmAxiomQuadFailed = true;
}

void CCollision::SetQmAxiomQuadTick(int Tick, int TickSpeed)
{
	if(m_pQmAxiomQuads && TickSpeed > 0)
		SetQmAxiomQuadTime((double(Tick) - m_QmAxiomRoundStartTick) / TickSpeed);
}

void CCollision::SetQmAxiomQuadTime(double Seconds)
{
	if(!std::isfinite(Seconds))
		return;
	m_QmAxiomQuadTime = Seconds;
	if(!m_pQmAxiomQuads)
		return;

	try
	{
		m_pQmAxiomQuads->SetTime(Seconds);
		return;
	}
	catch(const std::bad_alloc &)
	{
	}
	catch(const std::length_error &)
	{
	}
	// 更新失败时网格可能只更新了一部分，不再使用这份索引。
	m_pQmAxiomQuads.reset();
	m_QmAxiomQuadFailed = true;
}

int CCollision::GetQmAxiomQuadTile(vec2 Pos) const
{
	return m_pQmAxiomQuads ? m_pQmAxiomQuads->TileAt(Pos) : 0;
}

bool CCollision::HasQmAxiomQuadTile(vec2 Pos, int Tile) const
{
	return m_pQmAxiomQuads && m_pQmAxiomQuads->HasTile(Pos, Tile);
}

bool CCollision::HasQmAxiomQuadPenalty(vec2 Pos) const
{
	return m_pQmAxiomQuads && m_pQmAxiomQuads->HasPenalty(Pos);
}

std::vector<int> CCollision::GetQmAxiomQuadTiles(vec2 Pos) const
{
	return m_pQmAxiomQuads ? m_pQmAxiomQuads->TilesAt(Pos) : std::vector<int>{};
}

int CCollision::GetQmAxiomQuadTuneZone(vec2 Pos) const
{
	const int Zone = m_pQmAxiomQuads ? m_pQmAxiomQuads->TuneZoneAt(Pos) : 0;
	return Zone >= 0 && Zone < TuneZone::NUM ? Zone : 0;
}

bool CCollision::FindQmAxiomHookAnchor(vec2 Pos, int *pQuadIndex, vec2 *pLocalPos) const
{
	return m_pQmAxiomQuads && !IsSolid(round_to_int(Pos.x), round_to_int(Pos.y)) && m_pQmAxiomQuads->FindHookAnchor(Pos, pQuadIndex, pLocalPos);
}

bool CCollision::GetQmAxiomHookAnchor(int QuadIndex, vec2 LocalPos, vec2 *pWorldPos) const
{
	return m_pQmAxiomQuads && m_pQmAxiomQuads->HookAnchor(QuadIndex, LocalPos, pWorldPos);
}

bool CCollision::CheckQmAxiomQuadPoint(vec2 Pos) const
{
	return m_pQmAxiomQuads->TileAt(Pos, true) != 0;
}

void CCollision::FillAntibot(CAntibotMapData *pMapData) const
{
	if(!pMapData)
		return;

	pMapData->m_Width = m_Width;
	pMapData->m_Height = m_Height;
	if(!m_pTiles || m_Width <= 0 || m_Height <= 0)
	{
		pMapData->m_pTiles = nullptr;
		return;
	}

	if((size_t)m_Width > std::numeric_limits<size_t>::max() / (size_t)m_Height)
	{
		pMapData->m_pTiles = nullptr;
		return;
	}
	const size_t TileCount = (size_t)m_Width * (size_t)m_Height;
	if(TileCount > (size_t)std::numeric_limits<int>::max())
	{
		pMapData->m_pTiles = nullptr;
		return;
	}

	pMapData->m_pTiles = (unsigned char *)malloc(TileCount);
	if(!pMapData->m_pTiles)
		return;

	for(size_t i = 0; i < TileCount; i++)
	{
		pMapData->m_pTiles[i] = 0;
		if(m_pTiles[i].m_Index >= TILE_SOLID && m_pTiles[i].m_Index <= TILE_NOLASER)
		{
			pMapData->m_pTiles[i] = m_pTiles[i].m_Index;
		}
	}
}

enum
{
	MR_DIR_HERE = 0,
	MR_DIR_RIGHT,
	MR_DIR_DOWN,
	MR_DIR_LEFT,
	MR_DIR_UP,
	NUM_MR_DIRS
};

static int GetMoveRestrictionsRaw(int Direction, int Tile, int Flags)
{
	Flags = Flags & (TILEFLAG_XFLIP | TILEFLAG_YFLIP | TILEFLAG_ROTATE);
	switch(Tile)
	{
	case TILE_STOP:
		switch(Flags)
		{
		case ROTATION_0: return CANTMOVE_DOWN;
		case ROTATION_90: return CANTMOVE_LEFT;
		case ROTATION_180: return CANTMOVE_UP;
		case ROTATION_270: return CANTMOVE_RIGHT;

		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_0): return CANTMOVE_UP;
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_90): return CANTMOVE_RIGHT;
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_180): return CANTMOVE_DOWN;
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_270): return CANTMOVE_LEFT;
		}
		break;
	case TILE_STOPS:
		switch(Flags)
		{
		case ROTATION_0:
		case ROTATION_180:
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_0):
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_180):
			return CANTMOVE_DOWN | CANTMOVE_UP;
		case ROTATION_90:
		case ROTATION_270:
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_90):
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_270):
			return CANTMOVE_LEFT | CANTMOVE_RIGHT;
		}
		break;
	case TILE_STOPA:
		return CANTMOVE_LEFT | CANTMOVE_RIGHT | CANTMOVE_UP | CANTMOVE_DOWN;
	}
	return 0;
}

static int GetMoveRestrictionsMask(int Direction)
{
	switch(Direction)
	{
	case MR_DIR_HERE: return 0;
	case MR_DIR_RIGHT: return CANTMOVE_RIGHT;
	case MR_DIR_DOWN: return CANTMOVE_DOWN;
	case MR_DIR_LEFT: return CANTMOVE_LEFT;
	case MR_DIR_UP: return CANTMOVE_UP;
	default: dbg_assert_failed("Invalid Direction: %d", Direction);
	}
}

static int GetMoveRestrictions(int Direction, int Tile, int Flags)
{
	int Result = GetMoveRestrictionsRaw(Direction, Tile, Flags);
	// Generally, stoppers only have an effect if they block us from moving
	// *onto* them. The one exception is one-way blockers, they can also
	// block us from moving if we're on top of them.
	if(Direction == MR_DIR_HERE && Tile == TILE_STOP)
	{
		return Result;
	}
	return Result & GetMoveRestrictionsMask(Direction);
}

int CCollision::GetMoveRestrictions(CALLBACK_SWITCHACTIVE pfnSwitchActive, void *pUser, vec2 Pos, float Distance, int OverrideCenterTileIndex) const
{
	static const vec2 DIRECTIONS[NUM_MR_DIRS] =
		{
			vec2(0, 0),
			vec2(1, 0),
			vec2(0, 1),
			vec2(-1, 0),
			vec2(0, -1)};
	dbg_assert(0.0f <= Distance && Distance <= 32.0f, "Invalid Distance: %f", Distance);
	int Restrictions = 0;
	for(int d = 0; d < NUM_MR_DIRS; d++)
	{
		vec2 ModPos = Pos + DIRECTIONS[d] * Distance;
		int ModMapIndex = GetPureMapIndex(ModPos);
		if(d == MR_DIR_HERE && OverrideCenterTileIndex >= 0)
		{
			ModMapIndex = OverrideCenterTileIndex;
		}
		for(int Front = 0; Front < 2; Front++)
		{
			int Tile;
			int Flags;
			if(!Front)
			{
				Tile = GetTileIndex(ModMapIndex);
				Flags = GetTileFlags(ModMapIndex);
			}
			else
			{
				Tile = GetFrontTileIndex(ModMapIndex);
				Flags = GetFrontTileFlags(ModMapIndex);
			}
			Restrictions |= ::GetMoveRestrictions(d, Tile, Flags);
		}
		if(pfnSwitchActive)
		{
			CDoorTile DoorTile;
			GetDoorTile(ModMapIndex, &DoorTile);
			if((int)DoorTile.m_Number <= m_HighestSwitchNumber &&
				pfnSwitchActive(DoorTile.m_Number, pUser))
			{
				Restrictions |= ::GetMoveRestrictions(d, DoorTile.m_Index, DoorTile.m_Flags);
			}
		}
	}
	return Restrictions;
}

int CCollision::GetTile(int x, int y) const
{
	if(!m_pTiles || m_Width <= 0 || m_Height <= 0)
		return 0;

	int Nx = std::clamp(x / 32, 0, m_Width - 1);
	int Ny = std::clamp(y / 32, 0, m_Height - 1);
	const int Index = Ny * m_Width + Nx;

	if(m_pTiles[Index].m_Index >= TILE_SOLID && m_pTiles[Index].m_Index <= TILE_NOLASER)
		return m_pTiles[Index].m_Index;
	return 0;
}

static int LineMiss(vec2 Pos, vec2 *pOutCollision, vec2 *pOutBeforeCollision)
{
	if(pOutCollision)
		*pOutCollision = Pos;
	if(pOutBeforeCollision)
		*pOutBeforeCollision = Pos;
	return 0;
}

static bool CanSkipLineCells(vec2 First, vec2 Last)
{
	// 正坐标转 int 溢出时会回到首格。跨过这个边界的轴仍按原样逐点检查。
	const auto UsesUpperSentinel = [](float Coord) {
		return Coord > 0.0f && round_to_int(Coord) == std::numeric_limits<int>::min();
	};
	return UsesUpperSentinel(First.x) == UsesUpperSentinel(Last.x) &&
	       UsesUpperSentinel(First.y) == UsesUpperSentinel(Last.y);
}

static int LastLineSampleInCell(int Sample, int End, int Cell, int EndCell, const auto &CellAtSample)
{
	if(Cell == EndCell)
		return End;

	// 两轴各自单调，离开当前格后不会再回到这一格。
	int Low = Sample + 1;
	if(CellAtSample(Low) != Cell)
		return Sample;
	++Low;
	int High = End;
	while(Low < High)
	{
		const int Middle = Low + (High - Low) / 2;
		if(CellAtSample(Middle) == Cell)
			Low = Middle + 1;
		else
			High = Middle;
	}
	return Low - 1;
}

// TODO: rewrite this smarter!
static int QuadLineHit(int Tile, vec2 Pos0, vec2 Pos1, float Fraction, vec2 *pOutCollision, vec2 *pOutBeforeCollision)
{
	if(pOutCollision)
		*pOutCollision = mix(Pos0, Pos1, Fraction);
	if(pOutBeforeCollision)
	{
		const float Distance = distance(Pos0, Pos1);
		*pOutBeforeCollision = mix(Pos0, Pos1, std::max(0.0f, Fraction - (Distance > 0 ? 0.01f / Distance : 0)));
	}
	return Tile;
}

int CCollision::IntersectLine(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision, bool *pQmQuadIncomplete) const
{
	if(pQmQuadIncomplete)
		*pQmQuadIncomplete = false;
	const int End = round_truncate(distance(Pos0, Pos1) + 1.0f);
	if(!m_pTiles || End <= 0)
		return LineMiss(Pos1, pOutCollision, pOutBeforeCollision);

	float QuadFraction = 2;
	const int QuadHit = m_pQmAxiomQuads ? m_pQmAxiomQuads->IntersectLine(Pos0, Pos1, &QuadFraction, nullptr, pQmQuadIncomplete) : 0;
	const auto PosAtSample = [&](int Sample) {
		const float Fraction = Sample / (float)End;
		return mix(Pos0, Pos1, Fraction);
	};
	const auto CellAtSample = [&](int Sample) { return GetPureMapIndex(PosAtSample(Sample)); };
	const vec2 EndPos = !QuadHit && End > 1 ? PosAtSample(End) : Pos1;
	const int EndCell = !QuadHit && End > 1 && CanSkipLineCells(PosAtSample(0), EndPos) ? GetPureMapIndex(EndPos) : -1;
	vec2 Last = Pos0;
	for(int i = 0; i <= End; i++)
	{
		float a = i / (float)End;
		if(QuadHit && a > QuadFraction)
			return QuadLineHit(QuadHit, Pos0, Pos1, QuadFraction, pOutCollision, pOutBeforeCollision);
		vec2 Pos = mix(Pos0, Pos1, a);
		// Temporary position for checking collision
		int ix = round_to_int(Pos.x);
		int iy = round_to_int(Pos.y);

		if(IsSolid(ix, iy))
		{
			if(pOutCollision)
				*pOutCollision = Pos;
			if(pOutBeforeCollision)
				*pOutBeforeCollision = Last;
			return GetCollisionAt(ix, iy);
		}

		Last = Pos;
		if(EndCell >= 0)
		{
			const int LastSample = LastLineSampleInCell(i, End, GetPureMapIndex(Pos), EndCell, CellAtSample);
			if(LastSample == End)
				break;
			if(LastSample != i)
				Last = PosAtSample(LastSample);
			i = LastSample;
		}
	}
	if(QuadHit)
		return QuadLineHit(QuadHit, Pos0, Pos1, QuadFraction, pOutCollision, pOutBeforeCollision);
	return LineMiss(Pos1, pOutCollision, pOutBeforeCollision);
}

int CCollision::IntersectLineTeleHook(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision, int *pTeleNr) const
{
	return IntersectLineTeleHookImpl<false>(Pos0, Pos1, pOutCollision, pOutBeforeCollision, pTeleNr);
}

int CCollision::IntersectLineTeleHookForGuide(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision, int *pTeleNr) const
{
	return IntersectLineTeleHookImpl<true>(Pos0, Pos1, pOutCollision, pOutBeforeCollision, pTeleNr);
}

template<bool ForGuide>
int CCollision::IntersectLineTeleHookImpl(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision, int *pTeleNr) const
{
	if(pTeleNr)
		*pTeleNr = 0;
	const int End = round_truncate(distance(Pos0, Pos1) + 1.0f);
	if(!m_pTiles || End <= 0)
		return LineMiss(Pos1, pOutCollision, pOutBeforeCollision);

	float QuadFraction = 2;
	const int QuadHit = m_pQmAxiomQuads ? m_pQmAxiomQuads->IntersectLine(Pos0, Pos1, &QuadFraction) : 0;
	const auto PosAtSample = [&](int Sample) { return mix(Pos0, Pos1, Sample / (float)End); };
	int EndCell = -1;
	if constexpr(ForGuide)
	{
		if(!m_pQmAxiomQuads && End > 1 && CanSkipLineCells(PosAtSample(0), PosAtSample(End)))
			EndCell = GetPureMapIndex(PosAtSample(End));
	}
	vec2 Last = Pos0;
	int dx = 0, dy = 0; // Offset for checking the "through" tile
	ThroughOffset(Pos0, Pos1, &dx, &dy);
	for(int i = 0; i <= End; i++)
	{
		float a = i / (float)End;
		if(QuadHit && a > QuadFraction)
			return QuadLineHit(QuadHit, Pos0, Pos1, QuadFraction, pOutCollision, pOutBeforeCollision);
		vec2 Pos = mix(Pos0, Pos1, a);
		// Temporary position for checking collision
		int ix = round_to_int(Pos.x);
		int iy = round_to_int(Pos.y);

		int Index = GetPureMapIndex(Pos);
		if(pTeleNr)
		{
			if(g_Config.m_SvOldTeleportHook)
				*pTeleNr = IsTeleport(Index);
			else
				*pTeleNr = IsTeleportHook(Index);
		}
		if(pTeleNr && *pTeleNr)
		{
			if(pOutCollision)
				*pOutCollision = Pos;
			if(pOutBeforeCollision)
				*pOutBeforeCollision = Last;
			return TILE_TELEINHOOK;
		}

		int Hit = 0;
		const bool Solid = IsSolid(ix, iy);
		if(Solid)
		{
			if(!IsThrough(ix, iy, dx, dy, Pos0, Pos1))
				Hit = GetCollisionAt(ix, iy);
		}
		else if(IsHookBlocker(ix, iy, Pos0, Pos1))
		{
			Hit = TILE_NOHOOK;
		}
		if(Hit)
		{
			if(pOutCollision)
				*pOutCollision = Pos;
			if(pOutBeforeCollision)
				*pOutBeforeCollision = Last;
			return Hit;
		}

		if constexpr(ForGuide)
		{
			// 只有辅助线可跳过同一空格中的重复取样。实体格的穿透判断还要检查偏移位置。
			if(!Solid && EndCell >= 0)
			{
				const auto CellAtSample = [&](int Sample) { return GetPureMapIndex(PosAtSample(Sample)); };
				i = LastLineSampleInCell(i, End, Index, EndCell, CellAtSample);
				if(i == End)
					break;
				// 下一格的首次命中仍需返回原来逐点采样的前一个位置。
				if(pOutBeforeCollision)
					Last = PosAtSample(i);
				continue;
			}
		}
		Last = Pos;
	}
	if(QuadHit)
		return QuadLineHit(QuadHit, Pos0, Pos1, QuadFraction, pOutCollision, pOutBeforeCollision);
	return LineMiss(Pos1, pOutCollision, pOutBeforeCollision);
}

int CCollision::IntersectLineTeleWeapon(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision, int *pTeleNr, bool *pQmQuadIncomplete) const
{
	if(pTeleNr)
		*pTeleNr = 0;
	if(pQmQuadIncomplete)
		*pQmQuadIncomplete = false;
	const int End = round_truncate(distance(Pos0, Pos1) + 1.0f);
	if(!m_pTiles || End <= 0)
		return LineMiss(Pos1, pOutCollision, pOutBeforeCollision);

	float QuadFraction = 2;
	const int QuadHit = m_pQmAxiomQuads ? m_pQmAxiomQuads->IntersectLine(Pos0, Pos1, &QuadFraction, nullptr, pQmQuadIncomplete) : 0;
	const auto PosAtSample = [&](int Sample) {
		const float Fraction = Sample / (float)End;
		return mix(Pos0, Pos1, Fraction);
	};
	const auto CellAtSample = [&](int Sample) { return GetPureMapIndex(PosAtSample(Sample)); };
	const vec2 EndPos = !QuadHit && End > 1 ? PosAtSample(End) : Pos1;
	const int EndCell = !QuadHit && End > 1 && CanSkipLineCells(PosAtSample(0), EndPos) ? GetPureMapIndex(EndPos) : -1;
	vec2 Last = Pos0;
	for(int i = 0; i <= End; i++)
	{
		float a = i / (float)End;
		if(QuadHit && a > QuadFraction)
			return QuadLineHit(QuadHit, Pos0, Pos1, QuadFraction, pOutCollision, pOutBeforeCollision);
		vec2 Pos = mix(Pos0, Pos1, a);
		// Temporary position for checking collision
		int ix = round_to_int(Pos.x);
		int iy = round_to_int(Pos.y);

		int Index = GetPureMapIndex(Pos);
		if(pTeleNr)
		{
			if(g_Config.m_SvOldTeleportWeapons)
				*pTeleNr = IsTeleport(Index);
			else
				*pTeleNr = IsTeleportWeapon(Index);
		}
		if(pTeleNr && *pTeleNr)
		{
			if(pOutCollision)
				*pOutCollision = Pos;
			if(pOutBeforeCollision)
				*pOutBeforeCollision = Last;
			return TILE_TELEINWEAPON;
		}

		if(IsSolid(ix, iy))
		{
			if(pOutCollision)
				*pOutCollision = Pos;
			if(pOutBeforeCollision)
				*pOutBeforeCollision = Last;
			return GetCollisionAt(ix, iy);
		}

		Last = Pos;
		if(EndCell >= 0)
		{
			const int LastSample = LastLineSampleInCell(i, End, Index, EndCell, CellAtSample);
			if(LastSample == End)
				break;
			if(LastSample != i)
				Last = PosAtSample(LastSample);
			i = LastSample;
		}
	}
	if(QuadHit)
		return QuadLineHit(QuadHit, Pos0, Pos1, QuadFraction, pOutCollision, pOutBeforeCollision);
	return LineMiss(Pos1, pOutCollision, pOutBeforeCollision);
}

// TODO: OPT: rewrite this smarter!
void CCollision::MovePoint(vec2 *pInoutPos, vec2 *pInoutVel, float Elasticity, int *pBounces, bool *pQmQuadIncomplete) const
{
	if(pBounces)
		*pBounces = 0;
	if(pQmQuadIncomplete)
		*pQmQuadIncomplete = false;

	vec2 Pos = *pInoutPos;
	vec2 Vel = *pInoutVel;
	if(m_pQmAxiomQuads)
	{
		float Fraction;
		vec2 Normal;
		bool Incomplete = false;
		if(m_pQmAxiomQuads->IntersectLine(Pos, Pos + Vel, &Fraction, &Normal, &Incomplete) && !Incomplete)
		{
			vec2 Hit, Before;
			IntersectLine(Pos, Pos + Vel, &Hit, &Before, &Incomplete);
			// 静态图块先命中时沿用原有反弹规则。
			if(!Incomplete && distance(Pos, Hit) + 0.001f >= length(Vel) * Fraction)
			{
				*pInoutPos = Before;
				*pInoutVel = Vel - Normal * ((1 + Elasticity) * dot(Vel, Normal));
				if(pBounces)
					*pBounces = 1;
				return;
			}
		}
		// 索引不完整时下面的瓦片规则仍可给出一个方向，但它没有把四边形算进去，
		// 调用方需要知道这次反弹方向不可信。
		if(Incomplete && pQmQuadIncomplete)
			*pQmQuadIncomplete = true;
	}
	if(CheckPoint(Pos + Vel))
	{
		int Affected = 0;
		if(CheckPoint(Pos.x + Vel.x, Pos.y))
		{
			pInoutVel->x *= -Elasticity;
			if(pBounces)
				(*pBounces)++;
			Affected++;
		}

		if(CheckPoint(Pos.x, Pos.y + Vel.y))
		{
			pInoutVel->y *= -Elasticity;
			if(pBounces)
				(*pBounces)++;
			Affected++;
		}

		if(Affected == 0)
		{
			pInoutVel->x *= -Elasticity;
			pInoutVel->y *= -Elasticity;
		}
	}
	else
	{
		*pInoutPos = Pos + Vel;
	}
}

bool CCollision::TestTileBox(vec2 Pos, vec2 Size) const
{
	Size *= 0.5f;
	if(IsSolid(round_to_int(Pos.x - Size.x), round_to_int(Pos.y - Size.y)))
		return true;
	if(IsSolid(round_to_int(Pos.x + Size.x), round_to_int(Pos.y - Size.y)))
		return true;
	if(IsSolid(round_to_int(Pos.x - Size.x), round_to_int(Pos.y + Size.y)))
		return true;
	if(IsSolid(round_to_int(Pos.x + Size.x), round_to_int(Pos.y + Size.y)))
		return true;
	return false;
}

bool CCollision::TestBox(vec2 Pos, vec2 Size) const
{
	return TestTileBox(Pos, Size) || (m_pQmAxiomQuads && m_pQmAxiomQuads->TestBox(Pos, Size * 0.5f));
}

bool CCollision::IsOnGround(vec2 Pos, float Size) const
{
	if(CheckPoint(Pos.x + Size / 2, Pos.y + Size / 2 + 5))
		return true;
	if(CheckPoint(Pos.x - Size / 2, Pos.y + Size / 2 + 5))
		return true;

	return false;
}

void CCollision::PushBoxOutsideQmAxiomQuads(vec2 *pPos, vec2 *pVel, vec2 Size, vec2 Elasticity, bool *pGrounded) const
{
	if(!m_pQmAxiomQuads)
		return;
	for(int i = 0; i < 8; ++i)
	{
		vec2 Push, Normal;
		if(!m_pQmAxiomQuads->Pushout(*pPos, Size * 0.5f, &Push, &Normal))
			break;
		if(TestTileBox(*pPos + Push, Size))
			break;
		*pPos += Push;
		const float Into = dot(*pVel, Normal);
		if(Into < 0)
		{
			const float Bounce = std::clamp(std::fabs(Normal.x) * Elasticity.x + std::fabs(Normal.y) * Elasticity.y, 0.0f, 1.0f);
			*pVel -= Normal * ((1 + Bounce) * Into);
		}
		if(pGrounded && Normal.y < -0.5f)
			*pGrounded = true;
	}
}

void CCollision::MoveBox(vec2 *pInoutPos, vec2 *pInoutVel, vec2 Size, vec2 Elasticity, bool *pGrounded) const
{
	// do the move
	vec2 Pos = *pInoutPos;
	vec2 Vel = *pInoutVel;
	PushBoxOutsideQmAxiomQuads(&Pos, &Vel, Size, Elasticity, pGrounded);

	const float Distance = length(Vel);
	const int Max = round_truncate(Distance);

	if(Max >= 0 && Distance > 0.00001f)
	{
		float Fraction = 1.0f / (float)(Max + 1);
		float ElasticityX = std::clamp(Elasticity.x, -1.0f, 1.0f);
		float ElasticityY = std::clamp(Elasticity.y, -1.0f, 1.0f);

		for(int i = 0; i <= Max; i++)
		{
			// Early break as optimization to stop checking for collisions for
			// large distances after the obstacles we have already hit reduced
			// our speed to exactly 0.
			if(Vel == vec2(0, 0))
			{
				break;
			}

			vec2 NewPos = Pos + Vel * Fraction; // TODO: this row is not nice

			// Fraction can be very small and thus the calculation has no effect, no
			// reason to continue calculating.
			if(NewPos == Pos)
			{
				break;
			}

			if(TestBox(vec2(NewPos.x, NewPos.y), Size))
			{
				int Hits = 0;

				if(TestBox(vec2(Pos.x, NewPos.y), Size))
				{
					if(pGrounded && ElasticityY > 0 && Vel.y > 0)
						*pGrounded = true;
					NewPos.y = Pos.y;
					Vel.y *= -ElasticityY;
					Hits++;
				}

				if(TestBox(vec2(NewPos.x, Pos.y), Size))
				{
					NewPos.x = Pos.x;
					Vel.x *= -ElasticityX;
					Hits++;
				}

				// neither of the tests got a collision.
				// this is a real _corner case_!
				if(Hits == 0)
				{
					if(pGrounded && ElasticityY > 0 && Vel.y > 0)
						*pGrounded = true;
					NewPos.y = Pos.y;
					Vel.y *= -ElasticityY;
					NewPos.x = Pos.x;
					Vel.x *= -ElasticityX;
				}
			}

			Pos = NewPos;
		}
	}

	*pInoutPos = Pos;
	*pInoutVel = Vel;
}

// DDRace

int CCollision::IsSolid(int x, int y) const
{
	const int Index = GetTile(x, y);
	return Index == TILE_SOLID || Index == TILE_NOHOOK;
}

bool CCollision::IsThrough(int x, int y, int OffsetX, int OffsetY, vec2 Pos0, vec2 Pos1) const
{
	if(!m_pTiles)
		return false;

	const int Index = GetPureMapIndex(x, y);
	if(!IsValidTileIndex(Index, m_Width, m_Height))
		return false;

	if(m_pFront && (m_pFront[Index].m_Index == TILE_THROUGH_ALL || m_pFront[Index].m_Index == TILE_THROUGH_CUT))
		return true;
	if(m_pFront && m_pFront[Index].m_Index == TILE_THROUGH_DIR && ((m_pFront[Index].m_Flags == ROTATION_0 && Pos0.y > Pos1.y) || (m_pFront[Index].m_Flags == ROTATION_90 && Pos0.x < Pos1.x) || (m_pFront[Index].m_Flags == ROTATION_180 && Pos0.y < Pos1.y) || (m_pFront[Index].m_Flags == ROTATION_270 && Pos0.x > Pos1.x)))
		return true;
	const float OffsetPosX = static_cast<float>(static_cast<int64_t>(x) + OffsetX);
	const float OffsetPosY = static_cast<float>(static_cast<int64_t>(y) + OffsetY);
	const int OffsetIndex = GetPureMapIndex(OffsetPosX, OffsetPosY);
	if(!IsValidTileIndex(OffsetIndex, m_Width, m_Height))
		return false;

	return m_pTiles[OffsetIndex].m_Index == TILE_THROUGH || (m_pFront && m_pFront[OffsetIndex].m_Index == TILE_THROUGH);
}

bool CCollision::IsHookBlocker(int x, int y, vec2 Pos0, vec2 Pos1) const
{
	if(!m_pTiles)
		return false;

	const int Index = GetPureMapIndex(x, y);
	if(!IsValidTileIndex(Index, m_Width, m_Height))
		return false;

	if(m_pTiles[Index].m_Index == TILE_THROUGH_ALL || (m_pFront && m_pFront[Index].m_Index == TILE_THROUGH_ALL))
		return true;
	if(m_pTiles[Index].m_Index == TILE_THROUGH_DIR && ((m_pTiles[Index].m_Flags == ROTATION_0 && Pos0.y < Pos1.y) ||
								  (m_pTiles[Index].m_Flags == ROTATION_90 && Pos0.x > Pos1.x) ||
								  (m_pTiles[Index].m_Flags == ROTATION_180 && Pos0.y > Pos1.y) ||
								  (m_pTiles[Index].m_Flags == ROTATION_270 && Pos0.x < Pos1.x)))
		return true;
	if(m_pFront && m_pFront[Index].m_Index == TILE_THROUGH_DIR && ((m_pFront[Index].m_Flags == ROTATION_0 && Pos0.y < Pos1.y) || (m_pFront[Index].m_Flags == ROTATION_90 && Pos0.x > Pos1.x) || (m_pFront[Index].m_Flags == ROTATION_180 && Pos0.y > Pos1.y) || (m_pFront[Index].m_Flags == ROTATION_270 && Pos0.x < Pos1.x)))
		return true;
	return false;
}

int CCollision::IsWallJump(int Index) const
{
	if(!m_pTiles || !IsValidTileIndex(Index, m_Width, m_Height))
		return 0;

	return m_pTiles[Index].m_Index == TILE_WALLJUMP;
}

int CCollision::IsNoLaser(int x, int y) const
{
	return (CCollision::GetTile(x, y) == TILE_NOLASER);
}

int CCollision::IsFrontNoLaser(int x, int y) const
{
	return (CCollision::GetFrontTile(x, y) == TILE_NOLASER);
}

int CCollision::IsTeleport(int Index) const
{
	if(!m_pTele || !IsValidTileIndex(Index, m_Width, m_Height))
		return 0;

	if(m_pTele[Index].m_Type == TILE_TELEIN)
		return m_pTele[Index].m_Number;

	return 0;
}

int CCollision::IsEvilTeleport(int Index) const
{
	if(!m_pTele || !IsValidTileIndex(Index, m_Width, m_Height))
		return 0;

	if(m_pTele[Index].m_Type == TILE_TELEINEVIL)
		return m_pTele[Index].m_Number;

	return 0;
}

bool CCollision::IsCheckTeleport(int Index) const
{
	if(!m_pTele || !IsValidTileIndex(Index, m_Width, m_Height))
		return false;
	return m_pTele[Index].m_Type == TILE_TELECHECKIN;
}

bool CCollision::IsCheckEvilTeleport(int Index) const
{
	if(!m_pTele || !IsValidTileIndex(Index, m_Width, m_Height))
		return false;
	return m_pTele[Index].m_Type == TILE_TELECHECKINEVIL;
}

int CCollision::IsTeleCheckpoint(int Index) const
{
	if(!m_pTele || !IsValidTileIndex(Index, m_Width, m_Height))
		return 0;

	if(m_pTele[Index].m_Type == TILE_TELECHECK)
		return m_pTele[Index].m_Number;

	return 0;
}

int CCollision::IsTeleportWeapon(int Index) const
{
	if(!m_pTele || !IsValidTileIndex(Index, m_Width, m_Height))
		return 0;

	if(m_pTele[Index].m_Type == TILE_TELEINWEAPON)
		return m_pTele[Index].m_Number;

	return 0;
}

int CCollision::IsTeleportHook(int Index) const
{
	if(!m_pTele || !IsValidTileIndex(Index, m_Width, m_Height))
		return 0;

	if(m_pTele[Index].m_Type == TILE_TELEINHOOK)
		return m_pTele[Index].m_Number;

	return 0;
}

bool CCollision::IsSpeedup(int Index) const
{
	return m_pSpeedup && IsValidTileIndex(Index, m_Width, m_Height) && m_pSpeedup[Index].m_Force > 0;
}

int CCollision::IsTune(int Index) const
{
	if(!m_pTune || !IsValidTileIndex(Index, m_Width, m_Height))
		return 0;

	if(m_pTune[Index].m_Type)
		return m_pTune[Index].m_Number;

	return 0;
}

void CCollision::GetSpeedup(int Index, vec2 *pDir, int *pForce, int *pMaxSpeed, int *pType) const
{
	if(!m_pSpeedup || !IsValidTileIndex(Index, m_Width, m_Height))
		return;
	float Angle = m_pSpeedup[Index].m_Angle * (pi / 180.0f);
	*pForce = m_pSpeedup[Index].m_Force;
	*pType = m_pSpeedup[Index].m_Type;
	*pDir = direction(Angle);
	if(pMaxSpeed)
		*pMaxSpeed = m_pSpeedup[Index].m_MaxSpeed;
}

int CCollision::GetSwitchType(int Index) const
{
	if(!m_pSwitch || !IsValidTileIndex(Index, m_Width, m_Height))
		return 0;

	if(m_pSwitch[Index].m_Type > 0)
		return m_pSwitch[Index].m_Type;

	return 0;
}

int CCollision::GetSwitchNumber(int Index) const
{
	if(!m_pSwitch || !IsValidTileIndex(Index, m_Width, m_Height))
		return 0;

	if(m_pSwitch[Index].m_Type > 0 && m_pSwitch[Index].m_Number > 0 && m_pSwitch[Index].m_Number <= m_HighestSwitchNumber)
		return m_pSwitch[Index].m_Number;

	return 0;
}

int CCollision::GetSwitchDelay(int Index) const
{
	if(!m_pSwitch || !IsValidTileIndex(Index, m_Width, m_Height))
		return 0;

	if(m_pSwitch[Index].m_Type > 0)
		return m_pSwitch[Index].m_Delay;

	return 0;
}

int CCollision::MoverSpeed(int x, int y, vec2 *pSpeed) const
{
	if(!m_pTiles || m_Width <= 0 || m_Height <= 0)
		return 0;

	int Nx = std::clamp(x / 32, 0, m_Width - 1);
	int Ny = std::clamp(y / 32, 0, m_Height - 1);
	int Index = m_pTiles[Ny * m_Width + Nx].m_Index;

	if(Index != TILE_CP && Index != TILE_CP_F)
	{
		return 0;
	}

	vec2 Target;
	switch(m_pTiles[Ny * m_Width + Nx].m_Flags)
	{
	case ROTATION_0:
		Target.x = 0.0f;
		Target.y = -4.0f;
		break;
	case ROTATION_90:
		Target.x = 4.0f;
		Target.y = 0.0f;
		break;
	case ROTATION_180:
		Target.x = 0.0f;
		Target.y = 4.0f;
		break;
	case ROTATION_270:
		Target.x = -4.0f;
		Target.y = 0.0f;
		break;
	default:
		Target = vec2(0.0f, 0.0f);
		break;
	}
	if(Index == TILE_CP_F)
	{
		Target *= 4.0f;
	}
	*pSpeed = Target;
	return Index;
}

bool CCollision::HasHookTeleIns() const
{
	return m_HasHookTeleIns || (g_Config.m_SvOldTeleportHook && !m_TeleIns.empty());
}

int CCollision::GetPureMapIndex(float x, float y) const
{
	if(!m_pTiles || m_Width <= 0 || m_Height <= 0)
		return -1;

	int Nx = std::clamp(round_to_int(x) / 32, 0, m_Width - 1);
	int Ny = std::clamp(round_to_int(y) / 32, 0, m_Height - 1);
	return Ny * m_Width + Nx;
}

bool CCollision::TileExists(int Index) const
{
	if(!m_pTiles || !IsValidTileIndex(Index, m_Width, m_Height))
		return false;

	if((m_pTiles[Index].m_Index >= TILE_FREEZE && m_pTiles[Index].m_Index <= TILE_TELE_LASER_DISABLE) || (m_pTiles[Index].m_Index >= TILE_LFREEZE && m_pTiles[Index].m_Index <= TILE_LUNFREEZE))
		return true;
	if(m_pFront && ((m_pFront[Index].m_Index >= TILE_FREEZE && m_pFront[Index].m_Index <= TILE_TELE_LASER_DISABLE) || (m_pFront[Index].m_Index >= TILE_LFREEZE && m_pFront[Index].m_Index <= TILE_LUNFREEZE)))
		return true;
	if(m_pTele && (m_pTele[Index].m_Type == TILE_TELEIN || m_pTele[Index].m_Type == TILE_TELEINEVIL || m_pTele[Index].m_Type == TILE_TELECHECKINEVIL || m_pTele[Index].m_Type == TILE_TELECHECK || m_pTele[Index].m_Type == TILE_TELECHECKIN))
		return true;
	if(m_pSpeedup && m_pSpeedup[Index].m_Force > 0)
		return true;
	if(m_pDoor && m_pDoor[Index].m_Index)
		return true;
	if(m_pSwitch && m_pSwitch[Index].m_Type)
		return true;
	if(m_pTune && m_pTune[Index].m_Type)
		return true;
	return TileExistsNext(Index);
}

bool CCollision::TileExistsNext(int Index) const
{
	if(!m_pTiles || !IsValidTileIndex(Index, m_Width, m_Height))
		return false;
	int TileOnTheLeft = (Index - 1 > 0) ? Index - 1 : Index;
	int TileOnTheRight = (Index + 1 < m_Width * m_Height) ? Index + 1 : Index;
	int TileBelow = (Index + m_Width < m_Width * m_Height) ? Index + m_Width : Index;
	int TileAbove = (Index - m_Width > 0) ? Index - m_Width : Index;

	if((m_pTiles[TileOnTheRight].m_Index == TILE_STOP && m_pTiles[TileOnTheRight].m_Flags == ROTATION_270) || (m_pTiles[TileOnTheLeft].m_Index == TILE_STOP && m_pTiles[TileOnTheLeft].m_Flags == ROTATION_90))
		return true;
	if((m_pTiles[TileBelow].m_Index == TILE_STOP && m_pTiles[TileBelow].m_Flags == ROTATION_0) || (m_pTiles[TileAbove].m_Index == TILE_STOP && m_pTiles[TileAbove].m_Flags == ROTATION_180))
		return true;
	if(m_pTiles[TileOnTheRight].m_Index == TILE_STOPA || m_pTiles[TileOnTheLeft].m_Index == TILE_STOPA || (m_pTiles[TileOnTheRight].m_Index == TILE_STOPS || m_pTiles[TileOnTheLeft].m_Index == TILE_STOPS))
		return true;
	if(m_pTiles[TileBelow].m_Index == TILE_STOPA || m_pTiles[TileAbove].m_Index == TILE_STOPA || ((m_pTiles[TileBelow].m_Index == TILE_STOPS || m_pTiles[TileAbove].m_Index == TILE_STOPS) && m_pTiles[TileBelow].m_Flags | ROTATION_180 | ROTATION_0))
		return true;
	if(m_pFront)
	{
		if(m_pFront[TileOnTheRight].m_Index == TILE_STOPA || m_pFront[TileOnTheLeft].m_Index == TILE_STOPA || (m_pFront[TileOnTheRight].m_Index == TILE_STOPS || m_pFront[TileOnTheLeft].m_Index == TILE_STOPS))
			return true;
		if(m_pFront[TileBelow].m_Index == TILE_STOPA || m_pFront[TileAbove].m_Index == TILE_STOPA || ((m_pFront[TileBelow].m_Index == TILE_STOPS || m_pFront[TileAbove].m_Index == TILE_STOPS) && m_pFront[TileBelow].m_Flags | ROTATION_180 | ROTATION_0))
			return true;
		if((m_pFront[TileOnTheRight].m_Index == TILE_STOP && m_pFront[TileOnTheRight].m_Flags == ROTATION_270) || (m_pFront[TileOnTheLeft].m_Index == TILE_STOP && m_pFront[TileOnTheLeft].m_Flags == ROTATION_90))
			return true;
		if((m_pFront[TileBelow].m_Index == TILE_STOP && m_pFront[TileBelow].m_Flags == ROTATION_0) || (m_pFront[TileAbove].m_Index == TILE_STOP && m_pFront[TileAbove].m_Flags == ROTATION_180))
			return true;
	}
	if(m_pDoor)
	{
		if(m_pDoor[TileOnTheRight].m_Index == TILE_STOPA || m_pDoor[TileOnTheLeft].m_Index == TILE_STOPA || (m_pDoor[TileOnTheRight].m_Index == TILE_STOPS || m_pDoor[TileOnTheLeft].m_Index == TILE_STOPS))
			return true;
		if(m_pDoor[TileBelow].m_Index == TILE_STOPA || m_pDoor[TileAbove].m_Index == TILE_STOPA || ((m_pDoor[TileBelow].m_Index == TILE_STOPS || m_pDoor[TileAbove].m_Index == TILE_STOPS) && m_pDoor[TileBelow].m_Flags | ROTATION_180 | ROTATION_0))
			return true;
		if((m_pDoor[TileOnTheRight].m_Index == TILE_STOP && m_pDoor[TileOnTheRight].m_Flags == ROTATION_270) || (m_pDoor[TileOnTheLeft].m_Index == TILE_STOP && m_pDoor[TileOnTheLeft].m_Flags == ROTATION_90))
			return true;
		if((m_pDoor[TileBelow].m_Index == TILE_STOP && m_pDoor[TileBelow].m_Flags == ROTATION_0) || (m_pDoor[TileAbove].m_Index == TILE_STOP && m_pDoor[TileAbove].m_Flags == ROTATION_180))
			return true;
	}
	return false;
}

static int TileIndexFromCoord(float Coord, int Size)
{
	// NaN 与负数都落到首格，避免浮点转 int 的未定义行为。
	if(!(Coord > 0.0f))
		return 0;
	return (int)std::min((double)Coord / 32.0, (double)(Size - 1));
}

static int MapIndexFromPosition(vec2 Pos, int Width, int Height)
{
	return TileIndexFromCoord(Pos.y, Height) * Width + TileIndexFromCoord(Pos.x, Width);
}

int CCollision::GetMapIndex(vec2 Pos) const
{
	if(!m_pTiles || m_Width <= 0 || m_Height <= 0)
		return -1;

	const int Index = MapIndexFromPosition(Pos, m_Width, m_Height);

	if(TileExists(Index))
		return Index;
	else
		return -1;
}

std::vector<int> CCollision::GetMapIndices(vec2 PrevPos, vec2 Pos, unsigned MaxIndices) const
{
	std::vector<int> vIndices;
	if(!m_pTiles || m_Width <= 0 || m_Height <= 0)
		return vIndices;

	const float Distance = distance(PrevPos, Pos);
	const int End = round_truncate(Distance + 1.0f);
	if(End <= 0)
		return vIndices;

	if(Distance == 0)
	{
		const int Index = MapIndexFromPosition(Pos, m_Width, m_Height);
		if(TileExists(Index))
			vIndices.push_back(Index);
		return vIndices;
	}

	const auto IndexAtSample = [&](int Sample) {
		return MapIndexFromPosition(mix(PrevPos, Pos, Sample / Distance), m_Width, m_Height);
	};
	const int LastCell = IndexAtSample(End - 1);
	int LastIndex = 0;
	for(int Sample = 0; Sample < End;)
	{
		const int Index = IndexAtSample(Sample);
		if(Index != LastIndex && TileExists(Index))
		{
			if(MaxIndices && vIndices.size() > MaxIndices)
				break;
			vIndices.push_back(Index);
			LastIndex = Index;
		}
		if(Index == LastCell)
			break;

		// 两轴的样本坐标各自单调，离开当前格后不会再回到这一格。
		int Low = Sample + 1;
		int High = End - 1;
		while(Low < High)
		{
			const int Middle = Low + (High - Low) / 2;
			if(IndexAtSample(Middle) == Index)
				Low = Middle + 1;
			else
				High = Middle;
		}
		Sample = Low;
	}
	return vIndices;
}

vec2 CCollision::GetPos(int Index) const
{
	if(!IsValidTileIndex(Index, m_Width, m_Height))
		return vec2(0, 0);

	const int x = Index % m_Width;
	const int y = Index / m_Width;
	return vec2(static_cast<float>(static_cast<int64_t>(x) * 32 + 16), static_cast<float>(static_cast<int64_t>(y) * 32 + 16));
}

int CCollision::GetTileIndex(int Index) const
{
	if(!m_pTiles || !IsValidTileIndex(Index, m_Width, m_Height))
		return 0;
	return m_pTiles[Index].m_Index;
}

int CCollision::GetFrontTileIndex(int Index) const
{
	if(!m_pFront || !IsValidTileIndex(Index, m_Width, m_Height))
		return 0;
	return m_pFront[Index].m_Index;
}

int CCollision::GetTileFlags(int Index) const
{
	if(!m_pTiles || !IsValidTileIndex(Index, m_Width, m_Height))
		return 0;
	return m_pTiles[Index].m_Flags;
}

int CCollision::GetFrontTileFlags(int Index) const
{
	if(!m_pFront || !IsValidTileIndex(Index, m_Width, m_Height))
		return 0;
	return m_pFront[Index].m_Flags;
}

int CCollision::GetIndex(int Nx, int Ny) const
{
	if(!m_pTiles || !IsValidTileCoord(Nx, Ny, m_Width, m_Height))
		return 0;

	return m_pTiles[Ny * m_Width + Nx].m_Index;
}

int CCollision::GetIndex(vec2 PrevPos, vec2 Pos) const
{
	if(m_Width <= 0 || m_Height <= 0 || (!m_pTele && !m_pSpeedup))
		return -1;

	const float Distance = distance(PrevPos, Pos);
	const int DistanceRounded = round_truncate(std::ceil(Distance));
	if(DistanceRounded < 0)
		return -1;

	if(Distance == 0)
	{
		const int Index = MapIndexFromPosition(Pos, m_Width, m_Height);
		if(m_pTele || (m_pSpeedup && m_pSpeedup[Index].m_Force > 0))
			return Index;
	}

	for(int i = 0; i < DistanceRounded; i++)
	{
		const float a = static_cast<float>(i) / Distance;
		const int Index = MapIndexFromPosition(mix(PrevPos, Pos, a), m_Width, m_Height);
		if(m_pTele || (m_pSpeedup && m_pSpeedup[Index].m_Force > 0))
			return Index;
	}

	return -1;
}

int CCollision::GetFrontIndex(int Nx, int Ny) const
{
	if(!m_pFront || !IsValidTileCoord(Nx, Ny, m_Width, m_Height))
		return 0;
	return m_pFront[Ny * m_Width + Nx].m_Index;
}

int CCollision::GetFrontTile(int x, int y) const
{
	if(!m_pFront || m_Width <= 0 || m_Height <= 0)
		return 0;
	int Nx = std::clamp(x / 32, 0, m_Width - 1);
	int Ny = std::clamp(y / 32, 0, m_Height - 1);
	if(m_pFront[Ny * m_Width + Nx].m_Index == TILE_DEATH || m_pFront[Ny * m_Width + Nx].m_Index == TILE_NOLASER)
		return m_pFront[Ny * m_Width + Nx].m_Index;
	else
		return 0;
}

int CCollision::Entity(int x, int y, int Layer) const
{
	if(x < 0 || x >= m_Width || y < 0 || y >= m_Height)
		return 0;

	const int Index = y * m_Width + x;
	switch(Layer)
	{
	case LAYER_GAME:
		if(!m_pTiles)
			return 0;
		return m_pTiles[Index].m_Index - ENTITY_OFFSET;
	case LAYER_FRONT:
		if(!m_pFront)
			return 0;
		return m_pFront[Index].m_Index - ENTITY_OFFSET;
	case LAYER_SWITCH:
		if(!m_pSwitch)
			return 0;
		return m_pSwitch[Index].m_Type - ENTITY_OFFSET;
	case LAYER_TELE:
		if(!m_pTele)
			return 0;
		return m_pTele[Index].m_Type - ENTITY_OFFSET;
	case LAYER_SPEEDUP:
		if(!m_pSpeedup)
			return 0;
		return m_pSpeedup[Index].m_Type - ENTITY_OFFSET;
	case LAYER_TUNE:
		if(!m_pTune)
			return 0;
		return m_pTune[Index].m_Type - ENTITY_OFFSET;
	default:
		dbg_assert_failed("Invalid Layer: %d", Layer);
	}
}

void CCollision::SetCollisionAt(float x, float y, int Index)
{
	if(!m_pTiles || m_Width <= 0 || m_Height <= 0)
		return;

	int Nx = std::clamp(round_to_int(x) / 32, 0, m_Width - 1);
	int Ny = std::clamp(round_to_int(y) / 32, 0, m_Height - 1);

	m_pTiles[Ny * m_Width + Nx].m_Index = Index;
}

void CCollision::SetDoorCollisionAt(float x, float y, unsigned char Type, unsigned char Flags, unsigned char Number)
{
	if(!m_pDoor || m_Width <= 0 || m_Height <= 0)
		return;
	int Nx = std::clamp(round_to_int(x) / 32, 0, m_Width - 1);
	int Ny = std::clamp(round_to_int(y) / 32, 0, m_Height - 1);

	m_pDoor[Ny * m_Width + Nx].m_Index = Type;
	m_pDoor[Ny * m_Width + Nx].m_Flags = Flags;
	m_pDoor[Ny * m_Width + Nx].m_Number = Number;
}

void CCollision::SetDoorCollisionAt(float x, float y, int Type, int Flags, int Number)
{
	if(!in_range(Type, 0, 255) || !in_range(Flags, 0, 255) || !in_range(Number, 0, 255))
		return;

	SetDoorCollisionAt(x, y, static_cast<unsigned char>(Type), static_cast<unsigned char>(Flags), static_cast<unsigned char>(Number));
}

void CCollision::SetDoorCollisionLine(vec2 Pos, vec2 Direction, int Length, int Type, int Number)
{
	if(Length <= 1)
		return;
	// 门只采样 i < Length - 1。静态地图的阻挡和写入都以同一取整图块为准，
	// 逐格定位下一次采样，仍保留斜线穿过短角点时恰好落入该格的原始采样。
	const int End = Length - 2;
	const auto PosAtSample = [&](int Sample) { return Pos + Direction * Sample; };
	const auto CellAtSample = [&](int Sample) { return GetPureMapIndex(PosAtSample(Sample)); };
	const int EndCell = !m_pQmAxiomQuads && End > 1 && CanSkipLineCells(Pos, PosAtSample(End)) ? CellAtSample(End) : -1;
	for(int i = 0; i <= End; ++i)
	{
		const vec2 Current = PosAtSample(i);
		if(CheckPoint(Current))
			break;
		SetDoorCollisionAt(Current.x, Current.y, Type, 0, Number);
		if(EndCell >= 0 && i < End)
			i = LastLineSampleInCell(i, End, GetPureMapIndex(Current), EndCell, CellAtSample);
	}
}

void CCollision::GetDoorTile(int Index, CDoorTile *pDoorTile) const
{
	if(!pDoorTile)
		return;

	if(!m_pDoor || !IsValidTileIndex(Index, m_Width, m_Height) || !m_pDoor[Index].m_Index)
	{
		pDoorTile->m_Index = 0;
		pDoorTile->m_Flags = 0;
		pDoorTile->m_Number = 0;
		return;
	}
	*pDoorTile = m_pDoor[Index];
}

void ThroughOffset(vec2 Pos0, vec2 Pos1, int *pOffsetX, int *pOffsetY)
{
	float x = Pos0.x - Pos1.x;
	float y = Pos0.y - Pos1.y;
	if(absolute(x) > absolute(y))
	{
		if(x < 0)
		{
			*pOffsetX = -32;
			*pOffsetY = 0;
		}
		else
		{
			*pOffsetX = 32;
			*pOffsetY = 0;
		}
	}
	else
	{
		if(y < 0)
		{
			*pOffsetX = 0;
			*pOffsetY = -32;
		}
		else
		{
			*pOffsetX = 0;
			*pOffsetY = 32;
		}
	}
}

int CCollision::IntersectNoLaser(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const
{
	const float Distance = distance(Pos0, Pos1);
	const int DistanceRounded = round_truncate(std::ceil(Distance));
	if(!m_pTiles || DistanceRounded < 0)
		return LineMiss(Pos1, pOutCollision, pOutBeforeCollision);

	float QuadFraction = 2;
	const int QuadHit = m_pQmAxiomQuads ? m_pQmAxiomQuads->IntersectLine(Pos0, Pos1, &QuadFraction) : 0;
	vec2 Last = Pos0;

	for(int i = 0; i < DistanceRounded; i++)
	{
		float a = i / Distance;
		if(QuadHit && a > QuadFraction)
			return QuadLineHit(QuadHit, Pos0, Pos1, QuadFraction, pOutCollision, pOutBeforeCollision);
		vec2 Pos = mix(Pos0, Pos1, a);
		int Nx = std::clamp(round_to_int(Pos.x) / 32, 0, m_Width - 1);
		int Ny = std::clamp(round_to_int(Pos.y) / 32, 0, m_Height - 1);
		if(GetIndex(Nx, Ny) == TILE_SOLID || GetIndex(Nx, Ny) == TILE_NOHOOK || GetIndex(Nx, Ny) == TILE_NOLASER || GetFrontIndex(Nx, Ny) == TILE_NOLASER)
		{
			if(pOutCollision)
				*pOutCollision = Pos;
			if(pOutBeforeCollision)
				*pOutBeforeCollision = Last;
			if(GetFrontIndex(Nx, Ny) == TILE_NOLASER)
				return GetFrontCollisionAt(Pos.x, Pos.y);
			else
				return GetCollisionAt(Pos.x, Pos.y);
		}
		Last = Pos;
	}
	if(QuadHit)
		return QuadLineHit(QuadHit, Pos0, Pos1, QuadFraction, pOutCollision, pOutBeforeCollision);
	return LineMiss(Pos1, pOutCollision, pOutBeforeCollision);
}

int CCollision::IntersectNoLaserNoWalls(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const
{
	const float Distance = distance(Pos0, Pos1);
	const int DistanceRounded = round_truncate(std::ceil(Distance));
	if(!m_pTiles || DistanceRounded < 0)
		return LineMiss(Pos1, pOutCollision, pOutBeforeCollision);

	vec2 Last = Pos0;
	for(int i = 0; i < DistanceRounded; i++)
	{
		float a = (float)i / Distance;
		vec2 Pos = mix(Pos0, Pos1, a);
		if(IsNoLaser(round_to_int(Pos.x), round_to_int(Pos.y)) || IsFrontNoLaser(round_to_int(Pos.x), round_to_int(Pos.y)))
		{
			if(pOutCollision)
				*pOutCollision = Pos;
			if(pOutBeforeCollision)
				*pOutBeforeCollision = Last;
			if(IsNoLaser(round_to_int(Pos.x), round_to_int(Pos.y)))
				return GetCollisionAt(Pos.x, Pos.y);
			else
				return GetFrontCollisionAt(Pos.x, Pos.y);
		}
		Last = Pos;
	}
	return LineMiss(Pos1, pOutCollision, pOutBeforeCollision);
}

int CCollision::IntersectAir(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const
{
	const float Distance = distance(Pos0, Pos1);
	const int DistanceRounded = round_truncate(std::ceil(Distance));
	vec2 Last = Pos0;
	for(int i = 0; i < DistanceRounded; i++)
	{
		float a = (float)i / Distance;
		vec2 Pos = mix(Pos0, Pos1, a);
		if(IsSolid(round_to_int(Pos.x), round_to_int(Pos.y)) || (!GetTile(round_to_int(Pos.x), round_to_int(Pos.y)) && !GetFrontTile(round_to_int(Pos.x), round_to_int(Pos.y))))
		{
			if(pOutCollision)
				*pOutCollision = Pos;
			if(pOutBeforeCollision)
				*pOutBeforeCollision = Last;
			if(!GetTile(round_to_int(Pos.x), round_to_int(Pos.y)) && !GetFrontTile(round_to_int(Pos.x), round_to_int(Pos.y)))
				return -1;
			else if(!GetTile(round_to_int(Pos.x), round_to_int(Pos.y)))
				return GetTile(round_to_int(Pos.x), round_to_int(Pos.y));
			else
				return GetFrontTile(round_to_int(Pos.x), round_to_int(Pos.y));
		}
		Last = Pos;
	}
	return LineMiss(Pos1, pOutCollision, pOutBeforeCollision);
}

int CCollision::IsTimeCheckpoint(int Index) const
{
	if(!m_pTiles || !IsValidTileIndex(Index, m_Width, m_Height))
		return -1;

	int z = m_pTiles[Index].m_Index;
	if(z >= TILE_TIME_CHECKPOINT_FIRST && z <= TILE_TIME_CHECKPOINT_LAST)
		return z - TILE_TIME_CHECKPOINT_FIRST;
	return -1;
}

int CCollision::IsFrontTimeCheckpoint(int Index) const
{
	if(!m_pFront || !IsValidTileIndex(Index, m_Width, m_Height))
		return -1;

	int z = m_pFront[Index].m_Index;
	if(z >= TILE_TIME_CHECKPOINT_FIRST && z <= TILE_TIME_CHECKPOINT_LAST)
		return z - TILE_TIME_CHECKPOINT_FIRST;
	return -1;
}

vec2 CCollision::TeleAllGet(int Number, size_t Offset)
{
	if(m_TeleIns.contains(Number))
	{
		if(m_TeleIns[Number].size() > Offset)
			return m_TeleIns[Number][Offset];
		else
			Offset -= m_TeleIns[Number].size();
	}
	if(m_TeleOuts.contains(Number))
	{
		if(m_TeleOuts[Number].size() > Offset)
			return m_TeleOuts[Number][Offset];
		else
			Offset -= m_TeleOuts[Number].size();
	}
	if(m_TeleCheckOuts.contains(Number))
	{
		if(m_TeleCheckOuts[Number].size() > Offset)
			return m_TeleCheckOuts[Number][Offset];
		else
			Offset -= m_TeleCheckOuts[Number].size();
	}
	if(m_TeleOthers.contains(Number))
	{
		if(m_TeleOthers[Number].size() > Offset)
			return m_TeleOthers[Number][Offset];
	}
	return vec2(-1, -1);
}

size_t CCollision::TeleAllSize(int Number)
{
	size_t Total = 0;
	if(m_TeleIns.contains(Number))
		Total += m_TeleIns[Number].size();
	if(m_TeleOuts.contains(Number))
		Total += m_TeleOuts[Number].size();
	if(m_TeleCheckOuts.contains(Number))
		Total += m_TeleCheckOuts[Number].size();
	if(m_TeleOthers.contains(Number))
		Total += m_TeleOthers[Number].size();
	return Total;
}
