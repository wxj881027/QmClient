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
#include <game/penalty_sampling.h>
#include <game/qm_axiom_quad_collision.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>

template<typename TTile>
static TTile *ReadTileLayer(IMap &Map, int DataIndex, int TileCount, const std::function<bool()> &Cancelled)
{
	if(TileCount > Map.GetDataSize(DataIndex) / static_cast<int>(sizeof(TTile)))
		return nullptr;
	return static_cast<TTile *>(Cancelled ? Map.PrepareData(DataIndex, Cancelled) : Map.GetData(DataIndex));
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

bool CCollision::Init(CLayers *pLayers, const std::function<bool()> &Cancelled)
try
{
	Unload();

	m_pLayers = pLayers;
	if(!m_pLayers || !m_pLayers->Map() || !m_pLayers->GameLayer())
	{
		Unload();
		return false;
	}

	m_Width = m_pLayers->GameLayer()->m_Width;
	m_Height = m_pLayers->GameLayer()->m_Height;
	if(m_Width <= 0 || m_Height <= 0)
	{
		Unload();
		return false;
	}

	const int64_t TileCount64 = static_cast<int64_t>(m_Width) * m_Height;
	if(TileCount64 > std::numeric_limits<int>::max())
	{
		Unload();
		return false;
	}
	const int TileCount = static_cast<int>(TileCount64);

	// 可选图层缺失可以继续载入，但任务一旦取消就不能把空层当成有效结果。
	bool Aborted = false;
	std::function<bool()> Stop;
	if(Cancelled)
		Stop = [&] {
			if(!Aborted)
				Aborted = Cancelled();
			return Aborted;
		};
	IMap &Map = *m_pLayers->Map();
	m_pTiles = ReadTileLayer<CTile>(Map, m_pLayers->GameLayer()->m_Data, TileCount, Stop);
	if(!m_pTiles)
	{
		Unload();
		return false;
	}

	if(m_pLayers->TeleLayer())
		m_pTele = ReadTileLayer<CTeleTile>(Map, m_pLayers->TeleLayer()->m_Tele, TileCount, Stop);
	if(m_pLayers->SpeedupLayer())
		m_pSpeedup = ReadTileLayer<CSpeedupTile>(Map, m_pLayers->SpeedupLayer()->m_Speedup, TileCount, Stop);
	if(m_pLayers->SwitchLayer())
		m_pSwitch = ReadTileLayer<CSwitchTile>(Map, m_pLayers->SwitchLayer()->m_Switch, TileCount, Stop);
	if(m_pLayers->TuneLayer())
		m_pTune = ReadTileLayer<CTuneTile>(Map, m_pLayers->TuneLayer()->m_Tune, TileCount, Stop);
	if(m_pLayers->FrontLayer())
		m_pFront = ReadTileLayer<CTile>(Map, m_pLayers->FrontLayer()->m_Front, TileCount, Stop);

	if(Stop && Stop())
	{
		Unload();
		return false;
	}

	// 每批记录仍按地图索引处理。只在批次间检查取消，避免逐格回调。
	const auto Scan = [&](auto Process) {
		for(int First = 0; First < TileCount;)
		{
			if(Stop && Stop())
				return false;
			const int End = First + std::min(TileCount - First, 4096);
			for(int i = First; i < End; ++i)
				Process(i);
			First = End;
		}
		return true;
	};
	const auto CollectTele = [&](int i) {
		const unsigned char Number = m_pTele[i].m_Number;
		const unsigned char Type = m_pTele[i].m_Type;
		if(!Number || !Type)
			return;

		const vec2 TelePos(i % m_Width * 32.0f + 16.0f, i / m_Width * 32.0f + 16.0f);
		switch(Type)
		{
		case TILE_TELEIN: m_TeleIns.Add(Number, TelePos); break;
		case TILE_TELEOUT: m_TeleOuts.Add(Number, TelePos); break;
		case TILE_TELECHECKOUT: m_TeleCheckOuts.Add(Number, TelePos); break;
		default:
			m_TeleOthers.Add(Number, TelePos);
			if(Type == TILE_TELEINHOOK)
				m_HasHookTeleIns = true;
			break;
		}
	};
	if(m_pTele && !Scan(CollectTele))
	{
		Unload();
		return false;
	}

	if(m_pLayers->SwitchLayer())
	{
		// 有开关数据时一次写全门格，避免初始化后再遍历同一份内存。
		m_pDoor = m_pSwitch ? new CDoorTile[TileCount] : new CDoorTile[TileCount]{};
	}
	const auto InitializeDoor = [&](int i) {
		CSwitchTile &Tile = m_pSwitch[i];
		m_HighestSwitchNumber = std::max(m_HighestSwitchNumber, static_cast<int>(Tile.m_Number));
		m_pDoor[i] = {0, 0, Tile.m_Number};

		const unsigned char Index = Tile.m_Type;
		if(Index <= TILE_NPH_ENABLE &&
			!(Index >= TILE_JUMP && Index <= TILE_SUBTRACT_TIME) &&
			Index != TILE_ALLOW_TELE_GUN && Index != TILE_ALLOW_BLUE_TELE_GUN)
			Tile.m_Type = 0;
	};
	if((m_pSwitch && !Scan(InitializeDoor)) || (Stop && Stop()))
	{
		Unload();
		return false;
	}
	return true;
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
	// 只接管地图本身，不把临时世界登记的门或它们的借用关系移入新地图。
	while(Prepared.m_pDoorLines)
		Prepared.m_pDoorLines->Remove();
	m_pDoor = std::exchange(Prepared.m_pDoor, nullptr);
	m_HighestSwitchNumber = Prepared.m_HighestSwitchNumber;
	m_HasHookTeleIns = Prepared.m_HasHookTeleIns;
	std::swap(m_TeleIns, Prepared.m_TeleIns);
	std::swap(m_TeleOuts, Prepared.m_TeleOuts);
	std::swap(m_TeleCheckOuts, Prepared.m_TeleCheckOuts);
	std::swap(m_TeleOthers, Prepared.m_TeleOthers);
	Prepared.InvalidatePrediction();
}

void CCollision::InvalidatePrediction() noexcept
{
	// 资源可在后台准备并被接管。相同地址重新载图也不能复用旧角色和钩点。
	static std::atomic<uint64_t> s_Next{1};
	m_PredictionRevision = s_Next.fetch_add(1, std::memory_order_relaxed);
}

void CCollision::Unload()
{
	InvalidatePrediction();
	// 门实体可以比地图活得久。整层即将释放，无需逐门清格。
	while(m_pDoorLines)
		m_pDoorLines = m_pDoorLines->ReleaseLinks();
	m_DoorRevision = 0;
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

	m_TeleIns.Clear();
	m_TeleOuts.Clear();
	m_TeleCheckOuts.Clear();
	m_TeleOthers.Clear();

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
		if(m_pQmAxiomQuads)
			InvalidatePrediction();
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
		InvalidatePrediction();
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

void CCollision::SetQmAxiomQuadRoundStartTick(int Tick)
{
	if(Tick != m_QmAxiomRoundStartTick)
	{
		m_QmAxiomRoundStartTick = Tick;
		if(m_pQmAxiomQuads)
			InvalidatePrediction();
	}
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
	// 索引和几何缓冲均在加载时分配，更新及预测回退只改写已有数据。
	if(m_pQmAxiomQuads)
		m_pQmAxiomQuads->SetTime(Seconds);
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
	return m_pQmAxiomQuads && m_pQmAxiomQuads->HasPenaltyLayer() && m_pQmAxiomQuads->HasPenalty(Pos);
}

void CCollision::VisitQmAxiomQuadTilesImpl(vec2 Pos, void (*pVisit)(const void *, int), const void *pUser) const
{
	m_pQmAxiomQuads->VisitTilesAt(Pos, pVisit, pUser);
}

bool CCollision::HasPenaltyAt(int Index, vec2 Pos) const
{
	return QmCollision::HasPenaltyTile(*this, Index) || HasQmAxiomQuadPenalty(Pos);
}

namespace
{
	// 四角只需计算两列和两行。坐标与静态图格分开保存，单格内的动态边界仍逐点判断。
	struct SDeathBox
	{
		const CTile *m_pGame;
		const CTile *m_pFront;
		float m_aX[2];
		float m_aY[2];
		int m_aColumns[2];
		int m_aRows[2];

		SDeathBox(const CCollision &Map, vec2 Center, vec2 FirstOffset) :
			m_pGame(Map.GameLayer()), m_pFront(Map.FrontLayer()), m_aX{Center.x + FirstOffset.x, Center.x - FirstOffset.x}, m_aY{Center.y + FirstOffset.y, Center.y - FirstOffset.y}
		{
		}

		template<bool Rounded>
		void Project(int Width, int Height)
		{
			// 与 GetTile 和 GetFrontTile 一致。先偏移再取整，不能平移取整后的中心。
			for(int i = 0; i < 2; ++i)
			{
				const int X = round_to_int(m_aX[i]);
				const int Y = round_to_int(m_aY[i]);
				m_aColumns[i] = std::clamp(X / 32, 0, Width - 1);
				m_aRows[i] = std::clamp(Y / 32, 0, Height - 1) * Width;
				if constexpr(Rounded)
				{
					m_aX[i] = static_cast<float>(X);
					m_aY[i] = static_cast<float>(Y);
				}
			}
		}

		bool Death(int Index) const
		{
			return m_pGame[Index].m_Index == TILE_DEATH || (m_pFront && m_pFront[Index].m_Index == TILE_DEATH);
		}
		bool Visible(int Index) const
		{
			// 实体、死亡、禁钩或禁激光格优先于动态层，前景只独立贡献死亡判定。
			const int Tile = m_pGame[Index].m_Index;
			return Tile < TILE_SOLID || Tile > TILE_NOLASER;
		}
	};
}

template<bool RoundedWithCenter>
bool CCollision::HasDeathAtBox(vec2 Center, vec2 FirstOffset) const
{
	if(!m_pTiles || m_Width <= 0 || m_Height <= 0)
		return false;
	SDeathBox Box(*this, Center, FirstOffset);
	ivec2 RoundedCenter;
	int CenterIndex = -1;
	if constexpr(RoundedWithCenter)
	{
		RoundedCenter = ivec2(round_to_int(Center.x), round_to_int(Center.y));
		CenterIndex = std::clamp(RoundedCenter.x / 32, 0, m_Width - 1) +
			      std::clamp(RoundedCenter.y / 32, 0, m_Height - 1) * m_Width;
		if(Box.Death(CenterIndex))
			return true;
	}

	Box.Project<RoundedWithCenter>(m_Width, m_Height);
	if(!m_pQmAxiomQuads || !m_pQmAxiomQuads->HasDeathLayer())
	{
		const auto CornerDeath = [&](int Index) {
			if constexpr(RoundedWithCenter)
				if(Index == CenterIndex)
					return false;
			return Box.Death(Index);
		};
		const bool TwoRows = Box.m_aRows[0] != Box.m_aRows[1];
		const auto ColumnDeath = [&](int X) { return CornerDeath(X + Box.m_aRows[0]) || (TwoRows && CornerDeath(X + Box.m_aRows[1])); };
		return ColumnDeath(Box.m_aColumns[0]) || (Box.m_aColumns[0] != Box.m_aColumns[1] && ColumnDeath(Box.m_aColumns[1]));
	}

	std::array<vec2, RoundedWithCenter ? 5 : 4> aPoints;
	size_t Count = 0;
	if constexpr(RoundedWithCenter)
	{
		if(Box.Visible(CenterIndex))
			aPoints[Count++] = vec2(RoundedCenter.x, RoundedCenter.y);
	}
	for(int x = 0; x < 2; ++x)
		for(int y = 0; y < 2; ++y)
		{
			const int Index = Box.m_aColumns[x] + Box.m_aRows[y];
			if(Box.Death(Index))
				return true;
			if(Box.Visible(Index))
				aPoints[Count++] = vec2(Box.m_aX[x], Box.m_aY[y]);
		}
	return m_pQmAxiomQuads->HasDeathAtAny(std::span<const vec2>(aPoints.data(), Count));
}

CCollision::SCharacterCheckPoints CCollision::CharacterCheckPoints(vec2 Center, float CornerOffset) const
{
	SCharacterCheckPoints Result;
	SDeathBox Box(*this, Center, vec2(CornerOffset, CornerOffset));
	for(size_t i = 0; i < Result.m_aCorners.size(); ++i)
		Result.m_aCorners[i] = vec2(Box.m_aX[i / 2], Box.m_aY[i % 2]);

	const int Index = GetPureMapIndex(Center);
	if(Index < 0)
		return Result;
	const auto Freeze = [](int Tile) { return Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE; };
	Result.m_Freeze = Freeze(m_pTiles[Index].m_Index) || (m_pFront && Freeze(m_pFront[Index].m_Index)) ||
			  (m_pSwitch && Freeze(m_pSwitch[Index].m_Type));

	Box.Project<false>(m_Width, m_Height);
	const bool Dynamic = m_pQmAxiomQuads && m_pQmAxiomQuads->HasDeathLayer();
	uint8_t Visible = 0;
	for(size_t i = 0; i < Result.m_aCorners.size(); ++i)
	{
		const int Corner = Box.m_aColumns[i / 2] + Box.m_aRows[i % 2];
		if(Box.Death(Corner))
			Result.m_DeathMask |= 1u << i;
		else if(Dynamic && Box.Visible(Corner))
			Visible |= 1u << i;
	}
	if(Visible)
		Result.m_DeathMask |= m_pQmAxiomQuads->DeathCornerMask(Result.m_aCorners, Visible);
	return Result;
}

bool CCollision::HasDeathAtCorners(vec2 Center, vec2 FirstOffset) const
{
	return HasDeathAtBox<false>(Center, FirstOffset);
}

bool CCollision::EnteredDeathAtRoundedBox(vec2 Before, vec2 After, float CornerOffset) const
{
	// 两端均按步进后的地图判定，静止时不会新进入。终点安全时无须再查起点。
	const vec2 FirstOffset(CornerOffset, -CornerOffset);
	return Before != After && HasDeathAtBox<true>(After, FirstOffset) && !HasDeathAtBox<true>(Before, FirstOffset);
}

CQmAxiomPenaltyArea CCollision::PrepareQuadPenaltyArea(vec2 Center, float Radius) const
{
	return CQmAxiomPenaltyArea(m_pQmAxiomQuads.get(), Center, Radius);
}

int CCollision::GetQmAxiomQuadTuneZone(vec2 Pos) const
{
	const int Zone = m_pQmAxiomQuads ? m_pQmAxiomQuads->TuneZoneAt(Pos) : 0;
	return Zone >= 0 && Zone < TuneZone::NUM ? Zone : 0;
}

bool CCollision::FindQmAxiomHookAnchor(vec2 Pos, int *pQuadIndex, vec2 *pLocalPos) const
{
	const auto *pQuads = SolidQuads();
	return pQuads && !IsSolid(round_to_int(Pos.x), round_to_int(Pos.y)) && pQuads->FindHookAnchor(Pos, pQuadIndex, pLocalPos);
}

bool CCollision::GetQmAxiomHookAnchor(int QuadIndex, vec2 LocalPos, vec2 *pWorldPos) const
{
	return m_pQmAxiomQuads && m_pQmAxiomQuads->HookAnchor(QuadIndex, LocalPos, pWorldPos);
}

const CQmAxiomQuadCollision *CCollision::SolidQuads() const
{
	return m_pQmAxiomQuads && m_pQmAxiomQuads->HasSolidLayer() ? m_pQmAxiomQuads.get() : nullptr;
}

bool CCollision::CheckQmAxiomQuadPoint(vec2 Pos) const
{
	const auto *pQuads = SolidQuads();
	return pQuads && pQuads->TileAt(Pos, true) != 0;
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

static int GetMoveRestrictionsRaw(int Tile, int Flags)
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
	if(Tile < TILE_STOP || Tile > TILE_STOPA)
		return 0;
	const int Result = GetMoveRestrictionsRaw(Tile, Flags);
	// Generally, stoppers only have an effect if they block us from moving
	// *onto* them. The one exception is one-way blockers, they can also
	// block us from moving if we're on top of them.
	if(Direction == MR_DIR_HERE && Tile == TILE_STOP)
	{
		return Result;
	}
	return Result & GetMoveRestrictionsMask(Direction);
}

namespace
{
	struct SMoveSample
	{
		int m_Static;
		int m_Door;
		unsigned char m_Number;
	};

	SMoveSample MoveSample(int Direction, const CTile &Game, const CTile *pFront, const CDoorTile *pDoor, int HighestSwitch)
	{
		SMoveSample Result{GetMoveRestrictions(Direction, Game.m_Index, Game.m_Flags), 0, 0};
		if(pFront)
			Result.m_Static |= GetMoveRestrictions(Direction, pFront->m_Index, pFront->m_Flags);
		if(pDoor && pDoor->m_Number <= HighestSwitch)
		{
			Result.m_Door = GetMoveRestrictions(Direction, pDoor->m_Index, pDoor->m_Flags);
			Result.m_Number = pDoor->m_Number;
		}
		return Result;
	}

	// 两轴分别舍入。只允许以沿途索引覆盖中心，四个方向仍围绕人物实际位置。
	std::array<int, NUM_MR_DIRS> MoveSampleIndices(vec2 Pos, float Distance, int Width, int Height)
	{
		const auto Column = [&](float X) { return std::clamp(round_to_int(X) / 32, 0, Width - 1); };
		const auto Row = [&](float Y) { return std::clamp(round_to_int(Y) / 32, 0, Height - 1) * Width; };
		const int X = Column(Pos.x), Y = Row(Pos.y);
		return {Y + X, Y + Column(Pos.x + Distance), Row(Pos.y + Distance) + X,
			Y + Column(Pos.x - Distance), Row(Pos.y - Distance) + X};
	}
}

int CCollision::GetMoveRestrictions(CALLBACK_SWITCHACTIVE pfnSwitchActive, void *pUser, vec2 Pos, float Distance, int OverrideCenterTileIndex) const
{
	dbg_assert(0.0f <= Distance && Distance <= 32.0f, "Invalid Distance: %f", Distance);
	if(!m_pTiles || m_Width <= 0 || m_Height <= 0)
		return 0;
	if(Distance == 0.0f && OverrideCenterTileIndex < 0 && !pfnSwitchActive)
	{
		// 贴地检查的四个方向全是同一格，四个掩码的并集就是原始限制。
		const int Index = GetPureMapIndex(Pos);
		const auto &Tile = m_pTiles[Index];
		const int Game = GetMoveRestrictionsRaw(Tile.m_Index, Tile.m_Flags);
		return m_pFront ? Game | GetMoveRestrictionsRaw(m_pFront[Index].m_Index, m_pFront[Index].m_Flags) : Game;
	}

	auto aIndices = MoveSampleIndices(Pos, Distance, m_Width, m_Height);
	if(OverrideCenterTileIndex >= 0)
		aIndices[MR_DIR_HERE] = OverrideCenterTileIndex;
	int Restrictions = 0;
	for(int d = 0; d < NUM_MR_DIRS; ++d)
	{
		const int Index = aIndices[d];
		if(d == MR_DIR_HERE && !IsValidTileIndex(Index, m_Width, m_Height))
			continue;
		const auto Sample = MoveSample(d, m_pTiles[Index], m_pFront ? &m_pFront[Index] : nullptr,
			pfnSwitchActive && m_pDoor ? &m_pDoor[Index] : nullptr, m_HighestSwitchNumber);
		Restrictions |= Sample.m_Static;
		if(Sample.m_Door && pfnSwitchActive(Sample.m_Number, pUser))
			Restrictions |= Sample.m_Door;
	}
	return Restrictions;
}

CCollision::CCharacterTileProbe::CCharacterTileProbe(const CCollision &Map, vec2 Pos) :
	m_Map(Map)
{
	if(!Map.m_pTiles || Map.m_Width <= 0 || Map.m_Height <= 0)
		return;
	const auto aIndices = MoveSampleIndices(Pos, 18.0f, Map.m_Width, Map.m_Height);
	m_Center = aIndices[MR_DIR_HERE];
	for(int d = MR_DIR_RIGHT; d < NUM_MR_DIRS; ++d)
	{
		const int Index = aIndices[d];
		const auto Sample = MoveSample(d, Map.m_pTiles[Index], Map.m_pFront ? &Map.m_pFront[Index] : nullptr,
			Map.m_pDoor ? &Map.m_pDoor[Index] : nullptr, Map.m_HighestSwitchNumber);
		m_StaticMask |= Sample.m_Static;
		if(!Sample.m_Door)
			continue;
		// 同一门可能覆盖多个方向。只合并方向，开关在随后每次越格时重新读取。
		int i = 0;
		while(i < m_NumDoors && m_aDoors[i].m_Number != Sample.m_Number)
			++i;
		if(i == m_NumDoors)
			m_aDoors[m_NumDoors++] = {Sample.m_Number, 0};
		m_aDoors[i].m_Mask |= Sample.m_Door;
	}
}

SCharacterTileContact CCollision::CharacterTile(int Index, int MoveRestrictions, bool IncludeEffects) const
{
	SCharacterTileContact Result;
	Result.m_MoveRestrictions = MoveRestrictions;
	// 无有效路径格时只保留舍入后的中心阻挡，不能触发该格的冻结、开关或传送。
	if(!m_pTiles || !IsValidTileIndex(Index, m_Width, m_Height))
		return Result;
	Result.m_Index = Index;
	Result.m_Game = m_pTiles[Index].m_Index;
	Result.m_Front = m_pFront ? m_pFront[Index].m_Index : 0;
	if(IncludeEffects && m_pTele)
	{
		const auto &Tele = m_pTele[Index];
		Result.m_TeleType = Tele.m_Type;
		Result.m_TeleNumber = Tele.m_Number;
	}
	if(IncludeEffects && m_pSwitch)
	{
		const auto &Switch = m_pSwitch[Index];
		if(Switch.m_Type)
		{
			Result.m_SwitchType = Switch.m_Type;
			Result.m_SwitchNumber = Switch.m_Number <= m_HighestSwitchNumber ? Switch.m_Number : 0;
			Result.m_SwitchDelay = Switch.m_Delay;
		}
	}
	return Result;
}

SCharacterTileContact CCollision::CCharacterTileProbe::Sample(int Index, CALLBACK_SWITCHACTIVE pfnSwitchActive, void *pUser, bool IncludeEffects) const
{
	if(m_Center < 0)
		return {};
	int Restrictions = m_StaticMask;
	const int Center = Index < 0 ? m_Center : Index;
	if(IsValidTileIndex(Center, m_Map.m_Width, m_Map.m_Height))
	{
		const auto Local = MoveSample(MR_DIR_HERE, m_Map.m_pTiles[Center],
			m_Map.m_pFront ? &m_Map.m_pFront[Center] : nullptr, m_Map.m_pDoor ? &m_Map.m_pDoor[Center] : nullptr, m_Map.m_HighestSwitchNumber);
		Restrictions |= Local.m_Static;
		if(Local.m_Door && pfnSwitchActive && pfnSwitchActive(Local.m_Number, pUser))
			Restrictions |= Local.m_Door;
	}
	if(pfnSwitchActive)
		for(int i = 0; i < m_NumDoors; ++i)
			if(pfnSwitchActive(m_aDoors[i].m_Number, pUser))
				Restrictions |= m_aDoors[i].m_Mask;
	return m_Map.CharacterTile(Index, Restrictions, IncludeEffects);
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

static bool IsSolidTile(int Tile)
{
	return Tile == TILE_SOLID || Tile == TILE_NOHOOK;
}

static int LineMiss(vec2 Pos, vec2 *pOutCollision, vec2 *pOutBeforeCollision)
{
	if(pOutCollision)
		*pOutCollision = Pos;
	if(pOutBeforeCollision)
		*pOutBeforeCollision = Pos;
	return 0;
}

namespace
{
	template<typename T>
	struct SCellSample
	{
		int m_Sample;
		T m_Cell;
	};

	// 正坐标越过 int 上界后，round_to_int 返回 INT_MIN，碰撞格重新变成首格。
	// 分别标记两轴越界状态，同一格在越界前后的采样段不能合并。
	uint64_t RoundedCellKey(int Index, vec2 Pos)
	{
		constexpr float Limit = -static_cast<float>(std::numeric_limits<int>::min());
		return static_cast<uint32_t>(Index) | (uint64_t(Pos.x >= Limit) << 32) | (uint64_t(Pos.y >= Limit) << 33);
	}

	vec2 ThroughPosition(int X, int Y, int OffsetX, int OffsetY)
	{
		return vec2(static_cast<float>(static_cast<int64_t>(X) + OffsetX), static_cast<float>(static_cast<int64_t>(Y) + OffsetY));
	}
}

// 两轴各自单调，离开当前格后不会回来。上界始终是已求值的异格样本，
// 返回首次跨格的样本和索引，避免为了取索引再次计算同一位置。
template<typename T>
static SCellSample<T> NextCellSample(int Sample, T Cell, SCellSample<T> Upper, const auto &CellAtSample)
{
	int Low = Sample + 1;
	const auto Narrow = [&](int Middle) {
		const auto Index = CellAtSample(Middle);
		if(Index == Cell)
			Low = Middle + 1;
		else
			Upper = {Middle, Index};
	};
	// 长射线通常在一格宽度附近离开当前格。只缩小二分区间，仍用原浮点样本判定。
	if(Upper.m_Sample - Sample > 64)
		Narrow(Sample + 32);
	while(Low < Upper.m_Sample)
		Narrow(Low + (Upper.m_Sample - Low) / 2);
	return Upper;
}

template<typename T>
static int LastLineSampleInCell(int Sample, int End, T Cell, T EndCell, const auto &CellAtSample)
{
	if(Cell == EndCell || Sample >= End)
		return End;
	return NextCellSample(Sample, Cell, {End, EndCell}, CellAtSample).m_Sample - 1;
}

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

enum class CCollision::ELineMode
{
	SOLID,
	HOOK,
	WEAPON,
	NO_LASER,
	NO_LASER_NO_WALLS,
	AIR,
};

template<CCollision::ELineMode Mode>
int CCollision::TraceLine(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision, int *pTeleNr, const SQuadHit *pKnownHit) const
{
	constexpr bool Hook = Mode == ELineMode::HOOK;
	constexpr bool Weapon = Mode == ELineMode::WEAPON;
	constexpr bool Inclusive = Mode == ELineMode::SOLID || Hook || Weapon;
	constexpr bool CheckQuads = Inclusive || Mode == ELineMode::NO_LASER;
	if(pTeleNr)
		*pTeleNr = 0;

	// 钩子、武器和实体射线包含尾样本。激光遮挡与空气查询保持每单位一次、终点开区间。
	const float Distance = distance(Pos0, Pos1);
	const int Steps = round_truncate(Inclusive ? Distance + 1.0f : std::ceil(Distance));
	if(Steps < 0 || (Inclusive && Steps == 0) || (Mode != ELineMode::AIR && !m_pTiles))
		return LineMiss(Pos1, pOutCollision, pOutBeforeCollision);

	SQuadHit QuadHit;
	if constexpr(CheckQuads)
	{
		if(pKnownHit)
			QuadHit = *pKnownHit;
		else if(const auto *pQuads = SolidQuads())
			QuadHit.m_Tile = pQuads->IntersectLine(Pos0, Pos1, &QuadHit.m_Fraction);
	}
	const int End = Inclusive ? Steps : Steps - 1;
	const float Denominator = Inclusive ? static_cast<float>(Steps) : Distance;
	const auto PosAt = [&](int Sample) { return mix(Pos0, Pos1, Sample / Denominator); };
	const auto CellAt = [&](int Sample) {
		const vec2 Pos = PosAt(Sample);
		return RoundedCellKey(GetPureMapIndex(Pos), Pos);
	};
	// 移动四边形单独求整段的最近交点。跳过相同静态判定时，下一组开始前仍先比交点，
	// 若后面没有新格则在退出时返回该交点。恰好同一比例时保留原图块优先级。
	const bool Group = End > 1;
	const uint64_t EndCell = Group ? CellAt(End) : 0;
	int OffsetX = 0, OffsetY = 0;
	if constexpr(Hook)
		ThroughOffset(Pos0, Pos1, &OffsetX, &OffsetY);

	for(int i = 0; i <= End; ++i)
	{
		const float Amount = i / Denominator;
		if(QuadHit.m_Tile && Amount > QuadHit.m_Fraction)
			return QuadLineHit(QuadHit.m_Tile, Pos0, Pos1, QuadHit.m_Fraction, pOutCollision, pOutBeforeCollision);
		const vec2 Pos = mix(Pos0, Pos1, Amount);
		const int Index = GetPureMapIndex(Pos);
		const auto Hit = [&](int Result) {
			if(pOutCollision)
				*pOutCollision = Pos;
			// 前一格可能跨过多个样本，命中时才按原步长还原紧邻的那个位置。
			if(pOutBeforeCollision)
				*pOutBeforeCollision = i == 0 ? Pos0 : PosAt(i - 1);
			return Result;
		};
		if constexpr(Hook || Weapon)
		{
			if(pTeleNr)
			{
				if(Hook ? g_Config.m_SvOldTeleportHook : g_Config.m_SvOldTeleportWeapons)
					*pTeleNr = IsTeleport(Index);
				else
					*pTeleNr = Hook ? IsTeleportHook(Index) : IsTeleportWeapon(Index);
				if(*pTeleNr)
					return Hit(Hook ? TILE_TELEINHOOK : TILE_TELEINWEAPON);
			}
		}

		const int Tile = Index >= 0 ? m_pTiles[Index].m_Index : 0;
		const bool Solid = IsSolidTile(Tile);
		if constexpr(Hook)
		{
			const int X = round_to_int(Pos.x);
			const int Y = round_to_int(Pos.y);
			if(Solid)
			{
				if(!IsThrough(X, Y, OffsetX, OffsetY, Pos0, Pos1))
				{
					const int Result = GetCollisionAt(X, Y);
					if(Result)
						return Hit(Result);
					continue;
				}
				if(Group && i < End)
				{
					// 夹到地图边缘时，同一实体格内的穿透偏移格仍可能变化。
					// 只合并当前位置、整数复查位置和偏移位置三者都不变的采样段。
					const auto ThroughAt = [&](int Sample) {
						const vec2 Point = PosAt(Sample);
						const int Ix = round_to_int(Point.x), Iy = round_to_int(Point.y);
						const vec2 Center(Ix, Iy);
						const vec2 Offset = ThroughPosition(Ix, Iy, OffsetX, OffsetY);
						return std::array{RoundedCellKey(GetPureMapIndex(Point), Point),
							RoundedCellKey(GetPureMapIndex(Center), Center),
							RoundedCellKey(GetPureMapIndex(Offset), Offset)};
					};
					i = LastLineSampleInCell(i, End, ThroughAt(i), ThroughAt(End), ThroughAt);
				}
				continue;
			}
			if(IsHookBlocker(X, Y, Pos0, Pos1))
				return Hit(TILE_NOHOOK);
		}
		else if constexpr(Inclusive)
		{
			if(Solid)
				return Hit(GetCollisionAt(round_to_int(Pos.x), round_to_int(Pos.y)));
		}
		else if constexpr(Mode == ELineMode::AIR)
		{
			// 空气查询在实体格返回前景值，首次进入纯空气返回 -1。
			const int Front = GetFrontTile(round_to_int(Pos.x), round_to_int(Pos.y));
			if(Solid)
				return Hit(Front);
			if((Tile < TILE_SOLID || Tile > TILE_NOLASER) && !Front)
				return Hit(-1);
		}
		else
		{
			if(Tile == TILE_NOLASER || (m_pFront && Index >= 0 && m_pFront[Index].m_Index == TILE_NOLASER))
				return Hit(TILE_NOLASER);
			if(Mode == ELineMode::NO_LASER && Solid)
				return Hit(Tile);
		}
		if(Group)
			i = LastLineSampleInCell(i, End, RoundedCellKey(Index, Pos), EndCell, CellAt);
	}
	if(QuadHit.m_Tile)
		return QuadLineHit(QuadHit.m_Tile, Pos0, Pos1, QuadHit.m_Fraction, pOutCollision, pOutBeforeCollision);
	return LineMiss(Pos1, pOutCollision, pOutBeforeCollision);
}

int CCollision::IntersectLine(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const
{
	return TraceLine<ELineMode::SOLID>(Pos0, Pos1, pOutCollision, pOutBeforeCollision, nullptr);
}

int CCollision::IntersectLineTeleHook(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision, int *pTeleNr) const
{
	return TraceLine<ELineMode::HOOK>(Pos0, Pos1, pOutCollision, pOutBeforeCollision, pTeleNr);
}

int CCollision::IntersectLineTeleWeapon(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision, int *pTeleNr) const
{
	return TraceLine<ELineMode::WEAPON>(Pos0, Pos1, pOutCollision, pOutBeforeCollision, pTeleNr);
}

int CCollision::IntersectNoLaser(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const
{
	return TraceLine<ELineMode::NO_LASER>(Pos0, Pos1, pOutCollision, pOutBeforeCollision, nullptr);
}

int CCollision::IntersectNoLaserNoWalls(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const
{
	return TraceLine<ELineMode::NO_LASER_NO_WALLS>(Pos0, Pos1, pOutCollision, pOutBeforeCollision, nullptr);
}

int CCollision::IntersectAir(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const
{
	return TraceLine<ELineMode::AIR>(Pos0, Pos1, pOutCollision, pOutBeforeCollision, nullptr);
}

void CCollision::MovePoint(vec2 *pInoutPos, vec2 *pInoutVel, float Elasticity, int *pBounces) const
{
	if(pBounces)
		*pBounces = 0;

	vec2 Pos = *pInoutPos;
	vec2 Vel = *pInoutVel;
	if(const auto *pQuads = SolidQuads())
	{
		SQuadHit QuadHit;
		vec2 Normal;
		QuadHit.m_Tile = pQuads->IntersectLine(Pos, Pos + Vel, &QuadHit.m_Fraction, &Normal);
		if(QuadHit.m_Tile)
		{
			vec2 Hit, Before;
			// 反弹需要法线。沿用同一次四边形求交，只补查静态图块并保留原容差。
			TraceLine<ELineMode::SOLID>(Pos, Pos + Vel, &Hit, &Before, nullptr, &QuadHit);
			if(distance(Pos, Hit) + 0.001f >= length(Vel) * QuadHit.m_Fraction)
			{
				*pInoutPos = Before;
				*pInoutVel = Vel - Normal * ((1 + Elasticity) * dot(Vel, Normal));
				if(pBounces)
					*pBounces = 1;
				return;
			}
		}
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

namespace
{
	// 只在一次 MoveBox 内复用已经确认无实体的矩形，不依赖跨帧的地图版本或角色状态。
	struct SEmptyTiles
	{
		vec2 m_Min;
		vec2 m_Max;
		bool m_Valid = false;
	};

	bool TileBoxBlocked(const CTile *pTiles, int Width, int Height, vec2 Pos, vec2 Half, SEmptyTiles *pEmpty)
	{
		if(!pTiles || Width <= 0 || Height <= 0)
			return false;
		const vec2 Min = Pos - Half;
		const vec2 Max = Pos + Half;
		// 比较舍入前的原始角点。负坐标和越界处允许退回完整判定，不把步长合并成一次浮点移动。
		if(pEmpty && pEmpty->m_Valid && Min.x + 0.5f >= pEmpty->m_Min.x && Max.x + 0.5f < pEmpty->m_Max.x &&
			Min.y + 0.5f >= pEmpty->m_Min.y && Max.y + 0.5f < pEmpty->m_Max.y)
			return false;

		const int Left = std::clamp(round_to_int(Min.x) / 32, 0, Width - 1);
		const int Right = std::clamp(round_to_int(Max.x) / 32, 0, Width - 1);
		const int Top = std::clamp(round_to_int(Min.y) / 32, 0, Height - 1);
		const int Bottom = std::clamp(round_to_int(Max.y) / 32, 0, Height - 1);
		const auto Solid = [&](int X, int Y) { return IsSolidTile(pTiles[Y * Width + X].m_Index); };
		if(Solid(Left, Top) || (Left != Right && Solid(Right, Top)) ||
			(Top != Bottom && (Solid(Left, Bottom) || (Left != Right && Solid(Right, Bottom)))))
			return true;

		// 四角覆盖整个矩形且格线都能由 float 精确表示时，矩形内部任意一步都可复用。
		// 大尺寸盒子只测四角，中间可能藏有未检查的墙，不能据此扩大空区。
		constexpr int ExactCellLimit = 1 << std::numeric_limits<float>::digits;
		if(pEmpty && Half.x >= 0.0f && Half.y >= 0.0f &&
			Left <= Right && Right - Left <= 1 && Right < ExactCellLimit &&
			Top <= Bottom && Bottom - Top <= 1 && Bottom < ExactCellLimit)
		{
			pEmpty->m_Min = vec2(Left * 32.0f, Top * 32.0f);
			pEmpty->m_Max = vec2((Right + 1) * 32.0f, (Bottom + 1) * 32.0f);
			pEmpty->m_Valid = true;
		}
		return false;
	}
}

bool CCollision::TestTileBox(vec2 Pos, vec2 Size) const
{
	return TileBoxBlocked(m_pTiles, m_Width, m_Height, Pos, Size * 0.5f, nullptr);
}

bool CCollision::TestBox(vec2 Pos, vec2 Size) const
{
	if(TestTileBox(Pos, Size))
		return true;
	const auto *pQuads = SolidQuads();
	return pQuads && pQuads->TestBox(Pos, Size * 0.5f);
}

bool CCollision::IsOnGround(vec2 Pos, float Size) const
{
	const float Half = Size / 2;
	const vec2 Right(Pos.x + Half, Pos.y + Half + 5);
	const vec2 Left(Pos.x - Half, Right.y);
	if(m_pTiles && m_Width > 0 && m_Height > 0)
	{
		const int Row = std::clamp(round_to_int(Right.y) / 32, 0, m_Height - 1) * m_Width;
		const int X = std::clamp(round_to_int(Right.x) / 32, 0, m_Width - 1);
		if(IsSolidTile(m_pTiles[Row + X].m_Index))
			return true;
		const int OtherX = std::clamp(round_to_int(Left.x) / 32, 0, m_Width - 1);
		if(OtherX != X && IsSolidTile(m_pTiles[Row + OtherX].m_Index))
			return true;
	}
	const auto *pQuads = SolidQuads();
	if(!pQuads)
		return false;
	// 两个脚点之间的窄台不算落地。即使落在同一格内，也要分别保留精确浮点坐标。
	const CQmAxiomSolidSweep Sweep(*pQuads, Right, Left);
	return !Sweep.Empty() && (Sweep.CheckPoint(Right) || Sweep.CheckPoint(Left));
}

void CCollision::PushBoxOutsideQmAxiomQuads(const CQmAxiomSolidSweep &Sweep, vec2 *pPos, vec2 *pVel, vec2 Size, vec2 Elasticity, bool *pGrounded) const
{
	for(int i = 0; i < 8; ++i)
	{
		vec2 Push, Normal;
		if(!Sweep.Pushout(*pPos, &Push, &Normal))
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
	const vec2 Half = Size * 0.5f;
	const auto *pQuads = SolidQuads();
	std::optional<CQmAxiomSolidSweep> QuadSweep;
	if(pQuads)
	{
		QuadSweep.emplace(*pQuads, Pos, Vel, Half);
		if(!QuadSweep->Empty())
			PushBoxOutsideQmAxiomQuads(*QuadSweep, &Pos, &Vel, Size, Elasticity, pGrounded);
	}

	const float Distance = length(Vel);
	const int Max = round_truncate(Distance);

	if(Max >= 0 && Distance > 0.00001f)
	{
		float Fraction = 1.0f / (float)(Max + 1);
		float ElasticityX = std::clamp(Elasticity.x, -1.0f, 1.0f);
		float ElasticityY = std::clamp(Elasticity.y, -1.0f, 1.0f);
		SEmptyTiles Empty;
		// 挤出可能同时改变起点和反弹速度。仅在轨迹确实发生变化时重取新范围。
		if(pQuads && (Pos != *pInoutPos || Vel != *pInoutVel))
			QuadSweep.emplace(*pQuads, Pos, Vel, Half);
		const auto Blocked = [&](vec2 Point) {
			return TileBoxBlocked(m_pTiles, m_Width, m_Height, Point, Half, &Empty) ||
			       (QuadSweep && QuadSweep->TestBox(Point));
		};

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

			if(Blocked(NewPos))
			{
				int Hits = 0;

				if(Blocked(vec2(Pos.x, NewPos.y)))
				{
					if(pGrounded && ElasticityY > 0 && Vel.y > 0)
						*pGrounded = true;
					NewPos.y = Pos.y;
					Vel.y *= -ElasticityY;
					Hits++;
				}

				if(Blocked(vec2(NewPos.x, Pos.y)))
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
	return IsSolidTile(GetTile(x, y));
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
	const int OffsetIndex = GetPureMapIndex(ThroughPosition(x, y, OffsetX, OffsetY));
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

static void ReadSpeedup(const CSpeedupTile &Tile, vec2 *pDir, int *pForce, int *pMaxSpeed, int *pType)
{
	const float Angle = Tile.m_Angle * (pi / 180.0f);
	*pForce = Tile.m_Force;
	*pType = Tile.m_Type;
	*pDir = direction(Angle);
	if(pMaxSpeed)
		*pMaxSpeed = Tile.m_MaxSpeed;
}

void CCollision::GetSpeedup(int Index, vec2 *pDir, int *pForce, int *pMaxSpeed, int *pType) const
{
	if(m_pSpeedup && IsValidTileIndex(Index, m_Width, m_Height))
		ReadSpeedup(m_pSpeedup[Index], pDir, pForce, pMaxSpeed, pType);
}

bool CCollision::GetActiveSpeedup(int Index, vec2 *pDir, int *pForce, int *pMaxSpeed, int *pType) const
{
	if(!IsSpeedup(Index))
		return false;
	ReadSpeedup(m_pSpeedup[Index], pDir, pForce, pMaxSpeed, pType);
	return true;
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
	return m_HasHookTeleIns || (g_Config.m_SvOldTeleportHook && !m_TeleIns.Empty());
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
	// 保持原有的一维邻接边界，尤其是第 0 格与换行处。先比较再加宽度，避免超大地图的加法溢出。
	const int Left = Index > 1 ? Index - 1 : Index;
	const int Right = Index < m_Width * m_Height - 1 ? Index + 1 : Index;
	const int Below = Index < m_Width * (m_Height - 1) ? Index + m_Width : Index;
	const int Above = Index > m_Width ? Index - m_Width : Index;
	const auto Blocks = [](const auto &Tile, int Rotation) {
		// 路径候选保留所有双向和全向阻挡格。是否实际限制该方向由 GetMoveRestrictions 决定。
		return Tile.m_Index == TILE_STOPA || Tile.m_Index == TILE_STOPS || (Tile.m_Index == TILE_STOP && Tile.m_Flags == Rotation);
	};
	const auto LayerHasStopper = [&](const auto *pLayer) {
		return Blocks(pLayer[Right], ROTATION_270) || Blocks(pLayer[Left], ROTATION_90) ||
		       Blocks(pLayer[Below], ROTATION_0) || Blocks(pLayer[Above], ROTATION_180);
	};
	return LayerHasStopper(m_pTiles) || (m_pFront && LayerHasStopper(m_pFront)) || (m_pDoor && LayerHasStopper(m_pDoor));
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

int CCollision::TuneZoneAt(vec2 Pos) const
{
	// 调参格本身就满足 TileExists，不需要再读其它图层与相邻阻挡格。
	if(!m_pTune || !m_pTiles || m_Width <= 0 || m_Height <= 0)
		return 0;
	return IsTune(MapIndexFromPosition(Pos, m_Width, m_Height));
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

CCollision::CMapIndexScan::CMapIndexScan(const CCollision &Collision, vec2 PrevPos, vec2 Pos, unsigned MaxIndices) :
	m_Collision(Collision), m_Prev(PrevPos), m_Pos(Pos), m_MaxIndices(MaxIndices)
{
	if(!m_Collision.m_pTiles || m_Collision.m_Width <= 0 || m_Collision.m_Height <= 0)
		return;
	m_Distance = distance(m_Prev, m_Pos);
	m_End = round_truncate(m_Distance + 1.0f);
	if(m_End <= 0)
		return;
	m_LastCell = CellAt(m_End - 1);
}

vec2 CCollision::CMapIndexScan::PositionAt(int Sample) const
{
	// 保留除法再插值的顺序。浮点数足够大时，尾样本的比例可以略大于 1。
	return m_Distance == 0.0f ? m_Pos : mix(m_Prev, m_Pos, Sample / m_Distance);
}

int CCollision::CMapIndexScan::CellAt(int Sample)
{
	++m_SampleEvaluations;
	return MapIndexFromPosition(PositionAt(Sample), m_Collision.m_Width, m_Collision.m_Height);
}

int CCollision::CMapIndexScan::DestinationIndex()
{
	if(m_DestinationCell < 0 && m_Collision.m_pTiles && m_Collision.m_Width > 0 && m_Collision.m_Height > 0)
	{
		m_DestinationCell = m_Distance == 0.0f && IsValid() ? m_LastCell : MapIndexFromPosition(m_Pos, m_Collision.m_Width, m_Collision.m_Height);
		m_DestinationExists = m_Collision.TileExists(m_DestinationCell);
	}
	return m_DestinationExists ? m_DestinationCell : -1;
}

bool CCollision::CMapIndexScan::NextAcceptedIndex(int &Index)
{
	// 原接口在已交付数量大于 MaxIndices 时才停止，即非零上限允许额外一格。
	if(!IsValid() || (m_MaxIndices && m_Accepted > m_MaxIndices))
		return false;
	for(;;)
	{
		if(m_Sample < 0)
		{
			m_Sample = 0;
			m_Cell = m_End == 1 ? m_LastCell : CellAt(0);
		}
		else
		{
			if(m_Cell == m_LastCell)
				return false;
			const auto Next = NextCellSample(m_Sample, m_Cell, {m_End - 1, m_LastCell}, [this](int Sample) { return CellAt(Sample); });
			m_Sample = Next.m_Sample;
			m_Cell = Next.m_Cell;
		}
		++m_CellGroups;
		// 移动时初始上一个索引为 0，静止时原逻辑允许直接命中第 0 格。
		if(m_Distance != 0.0f && m_Cell == m_LastAccepted)
			continue;
		if(!(m_Cell == m_DestinationCell ? m_DestinationExists : m_Collision.TileExists(m_Cell)))
			continue;
		++m_Accepted;
		m_LastAccepted = m_Cell;
		Index = m_Cell;
		return true;
	}
}

bool CCollision::CMapIndexScan::ContainsTile(int Tile, vec2 Fallback)
{
	const auto Matches = [&](int Index) {
		return Index >= 0 && (m_Collision.GetTileIndex(Index) == Tile || m_Collision.GetFrontTileIndex(Index) == Tile);
	};
	int Index;
	while(NextAcceptedIndex(Index))
		if(Matches(Index))
			return true;
	return !m_Accepted && Matches(m_Collision.GetPureMapIndex(Fallback));
}

std::vector<int> CCollision::GetMapIndices(vec2 PrevPos, vec2 Pos, unsigned MaxIndices) const
{
	std::vector<int> vIndices;
	CMapIndexScan Scan(*this, PrevPos, Pos, MaxIndices);
	int Index;
	while(Scan.NextAcceptedIndex(Index))
		vIndices.push_back(Index);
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

	// 该查询使用 ceil 的开区间，传送层存在时保留原首样本规则，不能套用人物路径的过滤条件。
	const auto CellAt = [&](int Sample) {
		const vec2 Point = Distance == 0.0f ? Pos : mix(PrevPos, Pos, Sample / Distance);
		return MapIndexFromPosition(Point, m_Width, m_Height);
	};
	SCellSample<int> Current{0, CellAt(0)};
	if(m_pTele || m_pSpeedup[Current.m_Cell].m_Force > 0)
		return Current.m_Cell;
	if(DistanceRounded <= 1)
		return -1;
	const SCellSample<int> Last{DistanceRounded - 1, CellAt(DistanceRounded - 1)};
	while(Current.m_Cell != Last.m_Cell)
	{
		Current = NextCellSample(Current.m_Sample, Current.m_Cell, Last, CellAt);
		if(m_pSpeedup[Current.m_Cell].m_Force > 0)
			return Current.m_Cell;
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

	auto &Tile = m_pTiles[Ny * m_Width + Nx];
	if(Tile.m_Index != static_cast<unsigned char>(Index))
	{
		Tile.m_Index = static_cast<unsigned char>(Index);
		InvalidatePrediction();
	}
}

static bool WriteDoorTile(CDoorTile &Tile, const CDoorTile &Value)
{
	if(Tile.m_Index == Value.m_Index && Tile.m_Flags == Value.m_Flags && Tile.m_Number == Value.m_Number)
		return false;
	Tile = Value;
	return true;
}

void CCollision::SetDoorCollisionAt(float x, float y, unsigned char Type, unsigned char Flags, unsigned char Number)
{
	if(!m_pDoor || m_Width <= 0 || m_Height <= 0)
		return;
	int Nx = std::clamp(round_to_int(x) / 32, 0, m_Width - 1);
	int Ny = std::clamp(round_to_int(y) / 32, 0, m_Height - 1);

	if(WriteDoorTile(m_pDoor[Ny * m_Width + Nx], {Type, Flags, Number}))
		InvalidatePrediction();
}

void CCollision::SetDoorCollisionAt(float x, float y, int Type, int Flags, int Number)
{
	if(!in_range(Type, 0, 255) || !in_range(Flags, 0, 255) || !in_range(Number, 0, 255))
		return;

	SetDoorCollisionAt(x, y, static_cast<unsigned char>(Type), static_cast<unsigned char>(Flags), static_cast<unsigned char>(Number));
}

static int FirstSolidDoorSample(const CQmAxiomQuadCollision &Quads, int Begin, int End, const auto &PosAt)
{
	const vec2 First = PosAt(Begin);
	if(!std::isfinite(First.x) || !std::isfinite(First.y))
		return -1;
	const vec2 Last = PosAt(End);
	const CQmAxiomSolidSweep Sweep(Quads, First, Last);
	if(Sweep.Empty())
		return -1;
	if(Sweep.CheckPoint(First))
		return Begin;
	if(First == Last)
		return -1;

	// 地图外的长线可能全部夹在同一边格。只细分可能碰到动态墙的区间，按原采样序号先近后远。
	if(End - Begin > 64)
	{
		const int Mid = Begin + (End - Begin) / 2;
		const int Hit = FirstSolidDoorSample(Quads, Begin + 1, Mid, PosAt);
		return Hit >= 0 ? Hit : FirstSolidDoorSample(Quads, Mid + 1, End, PosAt);
	}
	for(int i = Begin + 1; i <= End; ++i)
		if(Sweep.CheckPoint(PosAt(i)))
			return i;
	return -1;
}

template<bool Clip>
int CCollision::VisitDoorCells(vec2 Pos, vec2 Direction, int End, const auto &Visit) const
{
	if(End < 0)
		return -1;
	// 写入和清除共用原浮点采样，仍保留斜线擦过格角的短暂采样。
	int LastWritten = -1;
	const auto PosAt = [&](int Sample) { return Pos + Direction * Sample; };
	const auto CellAt = [&](int Sample) {
		const vec2 Point = PosAt(Sample);
		return RoundedCellKey(GetPureMapIndex(Point), Point);
	};
	const uint64_t EndCell = CellAt(End);
	const auto *pQuads = Clip ? SolidQuads() : nullptr;
	for(int i = 0; i <= End;)
	{
		const vec2 First = PosAt(i);
		const int Index = GetPureMapIndex(First);
		if(Clip && IsSolidTile(m_pTiles[Index].m_Index))
			break;
		const int Last = LastLineSampleInCell(i, End, RoundedCellKey(Index, First), EndCell, CellAt);
		// 动态墙可能只盖住一个格子的一部分。首点已被挡就不写，中途被挡则此格已生效。
		const int Hit = pQuads ? FirstSolidDoorSample(*pQuads, i, Last, PosAt) : -1;
		if(Hit == i)
			break;
		Visit(Index);
		LastWritten = i;
		if(Hit >= 0)
			break;
		i = Last + 1;
	}
	return LastWritten;
}

void CCollision::SetDoorCollisionLine(vec2 Pos, vec2 Direction, int Length, int Type, int Number)
{
	if(Length <= 1 || !m_pDoor || !m_pTiles || m_Width <= 0 || m_Height <= 0 || !in_range(Type, 0, 255) || !in_range(Number, 0, 255))
		return;
	const CDoorTile Door{static_cast<unsigned char>(Type), 0, static_cast<unsigned char>(Number)};
	bool Changed = false;
	VisitDoorCells<true>(Pos, Direction, Length - 2, [&](int Index) { Changed |= WriteDoorTile(m_pDoor[Index], Door); });
	if(Changed)
		InvalidatePrediction();
}

CCollision::CDoorLine *CCollision::CDoorLine::ReleaseLinks() noexcept
{
	m_ppPrevious = nullptr;
	m_pMap = nullptr;
	return std::exchange(m_pNext, nullptr);
}

void CCollision::CDoorLine::Unlink() noexcept
{
	*m_ppPrevious = m_pNext;
	if(m_pNext)
		m_pNext->m_ppPrevious = m_ppPrevious;
	ReleaseLinks();
}

void CCollision::CDoorLine::Remove() noexcept
{
	if(!m_pMap)
		return;

	// 墙、门端点和地图时钟都可能已变化。旧范围不能再次按当前墙裁剪。
	bool Changed = false;
	m_pMap->VisitDoorCells<false>(m_Pos, m_Direction, m_Last, [&](int Index) {
		CDoorTile &Tile = m_pMap->m_pDoor[Index];
		if(Tile.m_Index == TILE_STOPA && Tile.m_Flags == 0 && Tile.m_Number == m_Number)
			Changed |= WriteDoorTile(Tile, {});
	});
	if(Changed)
		m_pMap->InvalidatePrediction();
	m_pMap->m_DoorRevision = 0;
	Unlink();
}

CCollision::CDoorUpdate::CDoorUpdate(CCollision &Map) :
	m_Map(Map),
	m_ppNext(&Map.m_pDoorLines),
	m_Reclip(Map.m_DoorRevision != Map.m_PredictionRevision || (Map.m_DoorTime != Map.m_QmAxiomQuadTime && Map.SolidQuads())),
	m_Rewrite(Map.m_DoorRevision != Map.m_PredictionRevision)
{
}

void CCollision::CDoorUpdate::Add(CDoorLine &Line, vec2 Pos, vec2 Direction, int Length, int Number)
{
	if(Length <= 1 || !m_Map.m_pDoor || !m_Map.m_pTiles || !in_range(Number, 0, 255))
		return;

	// 联网和练习各自持有门对象。未登记的对象可接管同序旧门的等价范围，不跨过中间层寻找匹配。
	CDoorLine *pPrior = Line.m_pMap ? &Line : *m_ppNext;
	const bool SameGeometry = pPrior && pPrior->m_pMap == &m_Map && pPrior->m_Pos == Pos && pPrior->m_Direction == Direction &&
				  pPrior->m_Length == Length && pPrior->m_Number == Number;
	// 时钟变动仍按当前墙位置裁剪。只移动到同一格内部时，实际门层不变。
	const int Last = SameGeometry && !m_Reclip ? pPrior->m_Last : m_Map.VisitDoorCells<true>(Pos, Direction, Length - 2, [](int) {});
	const bool SameCoverage = SameGeometry && Last == pPrior->m_Last;
	const bool Handoff = SameCoverage && pPrior != &Line;
	if(Handoff)
		pPrior->Unlink();
	else if(!SameCoverage)
		Line.Remove();

	if(!Line.m_pMap)
	{
		Line.m_Pos = Pos;
		Line.m_Direction = Direction;
		Line.m_Length = Length;
		Line.m_Number = Number;
		Line.m_Last = Last;
	}

	// 已提交的门占链表前缀。移动链接时不清碰撞，所有过期范围先撤销，再按新顺序覆盖。
	if(*m_ppNext != &Line)
	{
		if(Line.m_pMap)
			Line.Unlink();
		Line.m_pMap = &m_Map;
		Line.m_ppPrevious = m_ppNext;
		Line.m_pNext = *m_ppNext;
		if(Line.m_pNext)
			Line.m_pNext->m_ppPrevious = &Line.m_pNext;
		*m_ppNext = &Line;
		m_Rewrite |= !Handoff;
	}
	m_ppNext = &Line.m_pNext;
}

CCollision::CDoorUpdate::~CDoorUpdate()
{
	while(*m_ppNext)
	{
		(*m_ppNext)->Remove();
		m_Rewrite = true;
	}
	if(m_Rewrite)
	{
		bool Changed = false;
		for(auto *pLine = m_Map.m_pDoorLines; pLine; pLine = pLine->m_pNext)
		{
			const CDoorTile Door{TILE_STOPA, 0, static_cast<unsigned char>(pLine->m_Number)};
			m_Map.VisitDoorCells<false>(pLine->m_Pos, pLine->m_Direction, pLine->m_Last, [&](int Index) {
				Changed |= WriteDoorTile(m_Map.m_pDoor[Index], Door);
			});
		}
		if(Changed)
			m_Map.InvalidatePrediction();
	}
	m_Map.m_DoorTime = m_Map.m_QmAxiomQuadTime;
	m_Map.m_DoorRevision = m_Map.m_PredictionRevision;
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

void CTelePositionIndex::Clear()
{
	m_aSlots.fill(0);
	m_aOccupied.fill(0);
	m_vPositions.clear();
}

void CTelePositionIndex::Add(int Number, vec2 Position)
{
	if(Number <= 0 || Number > MAX_NUMBER)
		return;
	const int Index = Number - 1;
	auto &Slot = m_aSlots[Index];
	if(Slot)
	{
		m_vPositions[Slot - 1].push_back(Position);
		return;
	}
	m_vPositions.emplace_back(1, Position);
	Slot = static_cast<unsigned char>(m_vPositions.size());
	m_aOccupied[Index / 64] |= uint64_t{1} << (Index % 64);
}

const std::vector<vec2> &CTelePositionIndex::At(int Index) const
{
	static const std::vector<vec2> s_vEmpty;
	if(Index < 0 || Index >= MAX_NUMBER || !m_aSlots[Index])
		return s_vEmpty;
	return m_vPositions[m_aSlots[Index] - 1];
}

const std::vector<vec2> *CTelePositionIndex::AtOrBefore(int Number) const
{
	if(Number <= 0 || Empty())
		return nullptr;
	const int Last = std::min(Number, MAX_NUMBER) - 1;
	int Word = Last / 64;
	// 只保留不高于检查点的位。优先最高编号，跨越空编号不再逐个查找或写入空列表。
	uint64_t Bits = m_aOccupied[Word] & (~uint64_t{0} >> (63 - Last % 64));
	while(!Bits)
	{
		if(Word == 0)
			return nullptr;
		Bits = m_aOccupied[--Word];
	}
	return &At(Word * 64 + 63 - std::countl_zero(Bits));
}

vec2 CCollision::TeleAllGet(int Number, size_t Offset) const
{
	for(const auto *pGroup : {&m_TeleIns, &m_TeleOuts, &m_TeleCheckOuts, &m_TeleOthers})
	{
		const auto &vTargets = pGroup->At(Number);
		if(Offset < vTargets.size())
			return vTargets[Offset];
		Offset -= vTargets.size();
	}
	return vec2(-1, -1);
}

size_t CCollision::TeleAllSize(int Number) const
{
	return TeleIns(Number).size() + TeleOuts(Number).size() + TeleCheckOuts(Number).size() + TeleOthers(Number).size();
}
