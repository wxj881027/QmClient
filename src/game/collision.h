/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_COLLISION_H
#define GAME_COLLISION_H

#include <base/vmath.h>

#include <engine/shared/protocol.h>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

class CTile;
class CLayers;
class CTeleTile;
class CSpeedupTile;
class CSwitchTile;
class CTuneTile;
class CDoorTile;
class CQmAxiomQuadCollision;
class CQmAxiomPenaltyArea;
class CQmAxiomSolidSweep;

enum
{
	CANTMOVE_LEFT = 1 << 0,
	CANTMOVE_RIGHT = 1 << 1,
	CANTMOVE_UP = 1 << 2,
	CANTMOVE_DOWN = 1 << 3,
};

vec2 ClampVel(int MoveRestriction, vec2 Vel);

typedef bool (*CALLBACK_SWITCHACTIVE)(unsigned char Number, void *pUser);
struct CAntibotMapData;

// 一次越格的只读结果。移动限制包含当前开关状态，不能跨格或跨世界缓存。
struct SCharacterTileContact
{
	int m_Index = -1;
	int m_MoveRestrictions = 0;
	unsigned char m_Game = 0;
	unsigned char m_Front = 0;
	unsigned char m_TeleType = 0;
	unsigned char m_TeleNumber = 0;
	unsigned char m_SwitchType = 0;
	unsigned char m_SwitchNumber = 0;
	unsigned char m_SwitchDelay = 0;
};

// 地图传送编号是 1 到 255。只为实际存在的编号分配位置列表，列表内保留地图遍历顺序。
class CTelePositionIndex
{
	static constexpr int MAX_NUMBER = 255;
	std::array<unsigned char, MAX_NUMBER> m_aSlots{};
	std::array<uint64_t, (MAX_NUMBER + 63) / 64> m_aOccupied{};
	std::vector<std::vector<vec2>> m_vPositions;

public:
	void Clear();
	bool Empty() const { return m_vPositions.empty(); }
	void Add(int Number, vec2 Position);
	// DDNet 的直接读取沿用从 0 开始的索引。检查点回退使用快照里的原始编号。
	const std::vector<vec2> &At(int Index) const;
	const std::vector<vec2> *AtOrBefore(int Number) const;
};

class CCollision
{
public:
	CCollision();
	~CCollision();

	void Init(CLayers *pLayers);
	void AdoptPrepared(CCollision &&Prepared, CLayers *pLayers);
	void Unload();
	void FillAntibot(CAntibotMapData *pMapData) const;

	bool CheckPoint(float x, float y) const { return IsSolid(round_to_int(x), round_to_int(y)) || (m_pQmAxiomQuads && CheckQmAxiomQuadPoint(vec2(x, y))); }
	bool CheckPoint(vec2 Pos) const { return CheckPoint(Pos.x, Pos.y); }
	int GetCollisionAt(float x, float y) const
	{
		const int Tile = GetTile(round_to_int(x), round_to_int(y));
		return Tile ? Tile : (m_pQmAxiomQuads ? GetQmAxiomQuadTile(vec2(x, y)) : 0);
	}
	int GetWidth() const { return m_Width; }
	int GetHeight() const { return m_Height; }
	int IntersectLine(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision, bool *pQmQuadIncomplete = nullptr) const;
	int IntersectLineTeleWeapon(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision, int *pTeleNr = nullptr, bool *pQmQuadIncomplete = nullptr) const;
	int IntersectLineTeleHook(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision, int *pTeleNr = nullptr) const;
	void MovePoint(vec2 *pInoutPos, vec2 *pInoutVel, float Elasticity, int *pBounces, bool *pQmQuadIncomplete = nullptr) const;
	void MoveBox(vec2 *pInoutPos, vec2 *pInoutVel, vec2 Size, vec2 Elasticity, bool *pGrounded = nullptr) const;
	bool TestBox(vec2 Pos, vec2 Size) const;
	bool IsOnGround(vec2 Pos, float Size) const;

	void SetQmAxiomQuadCollision(bool Enabled);
	bool QmAxiomQuadCollisionEnabled() const { return m_pQmAxiomQuads != nullptr; }
	// 版本只标识决定某一物理 tick 的碰撞数据。渲染插值和临时回拨不改变它。
	uint64_t PredictionRevision() const { return m_PredictionRevision; }
	void SetQmAxiomQuadRoundStartTick(int Tick);
	void SetQmAxiomQuadTick(int Tick, int TickSpeed);
	void SetQmAxiomQuadTime(double Seconds);
	double QmAxiomQuadTime() const { return m_QmAxiomQuadTime; }
	int GetQmAxiomQuadTile(vec2 Pos) const;
	bool HasQmAxiomQuadTile(vec2 Pos, int Tile) const;
	bool HasQmAxiomQuadPenalty(vec2 Pos) const;
	bool HasPenaltyAt(vec2 Pos) const { return HasPenaltyAt(GetPureMapIndex(Pos), Pos); }
	bool HasPenaltyAt(int Index, vec2 Pos) const;
	// 先检查指定的角，再依次翻转纵横偏移，保留调用点原有的采样顺序。
	bool HasDeathAtCorners(vec2 Center, vec2 FirstOffset) const;
	// 碰撞点显示需要所有角的独立结果，顺序为右下、右上、左下、左上。中心只读静态冻结层。
	struct SCharacterCheckPoints
	{
		std::array<vec2, 4> m_aCorners;
		uint8_t m_DeathMask = 0;
		bool m_Freeze = false;
	};
	SCharacterCheckPoints CharacterCheckPoints(vec2 Center, float CornerOffset) const;
	// 两端同一地图时刻，中心和四角先取整再查动态层。只判断新进入，不把沿途穿越算作落点。
	bool EnteredDeathAtRoundedBox(vec2 Before, vec2 After, float CornerOffset) const;
	CQmAxiomPenaltyArea PrepareQuadPenaltyArea(vec2 Center, float Radius) const;
	// 按原图顺序同步访问，位置按值固定。可嵌套只读查询，访问期间不能更换地图或推进包络。
	template<typename TVisit>
	void VisitQmAxiomQuadTiles(vec2 Pos, const TVisit &Visit) const
	{
		if(m_pQmAxiomQuads)
			VisitQmAxiomQuadTilesImpl(Pos, [](const void *pUser, int Tile) { (*static_cast<const TVisit *>(pUser))(Tile); }, &Visit);
	}
	int GetQmAxiomQuadTuneZone(vec2 Pos) const;
	bool FindQmAxiomHookAnchor(vec2 Pos, int *pQuadIndex, vec2 *pLocalPos) const;
	bool GetQmAxiomHookAnchor(int QuadIndex, vec2 LocalPos, vec2 *pWorldPos) const;

	// DDRace
	void SetCollisionAt(float x, float y, int Index);
	void SetDoorCollisionAt(float x, float y, unsigned char Type, unsigned char Flags, unsigned char Number);
	void SetDoorCollisionAt(float x, float y, int Type, int Flags, int Number);
	void SetDoorCollisionLine(vec2 Pos, vec2 Direction, int Length, int Type, int Number);
	void GetDoorTile(int Index, CDoorTile *pDoorTile) const;

	// 登记一条已发布的预测门线。射线只写入连续前缀，保存最后一格的首个采样即可原样撤销。
	class CDoorUpdate;
	class CDoorLine
	{
		friend class CCollision;
		friend class CDoorUpdate;
		CCollision *m_pMap = nullptr;
		CDoorLine **m_ppPrevious = nullptr;
		CDoorLine *m_pNext = nullptr;
		vec2 m_Pos{};
		vec2 m_Direction{};
		int m_Length = 0;
		int m_Number = 0;
		int m_Last = -1;

		void Unlink() noexcept;

	public:
		CDoorLine() = default;
		CDoorLine(const CDoorLine &) = delete;
		CDoorLine &operator=(const CDoorLine &) = delete;
		~CDoorLine() { Remove(); }
		// 复用门对象而不发布新碰撞时，按旧登记撤销当前范围。
		void Remove() noexcept;
	};

	// 一次按原覆盖顺序发布整个世界的门。未提交的旧线（含另一世界的门）在作用域结束时撤销。
	class CDoorUpdate
	{
		CCollision &m_Map;
		CDoorLine **m_ppNext;
		bool m_Reclip;
		bool m_Rewrite;

	public:
		explicit CDoorUpdate(CCollision &Map);
		CDoorUpdate(const CDoorUpdate &) = delete;
		CDoorUpdate &operator=(const CDoorUpdate &) = delete;
		~CDoorUpdate();
		bool CanReuseGeometry(const CDoorLine &Line, vec2 Pos) const { return Line.m_pMap == &m_Map && Line.m_Pos == Pos && m_Map.m_DoorRevision == m_Map.m_PredictionRevision; }
		void Add(CDoorLine &Line, vec2 Pos, vec2 Direction, int Length, int Number);
	};

	int GetFrontCollisionAt(float x, float y) const { return GetFrontTile(round_to_int(x), round_to_int(y)); }
	int IntersectNoLaser(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const;
	int IntersectNoLaserNoWalls(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const;
	int IntersectAir(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const;
	int GetIndex(int x, int y) const;
	int GetIndex(vec2 PrevPos, vec2 Pos) const;
	int GetFrontIndex(int x, int y) const;

	SCharacterTileContact CharacterTile(int Index, int MoveRestrictions, bool IncludeEffects = true) const;

	// 角色沿途每次只更换中心格，四周始终以本次角色位置为准。只保存门的方向和编号。
	class CCharacterTileProbe
	{
		const CCollision &m_Map;
		int m_Center = -1;
		int m_StaticMask = 0;
		struct SDoor
		{
			unsigned char m_Number;
			unsigned char m_Mask;
		};
		std::array<SDoor, 4> m_aDoors;
		int m_NumDoors = 0;

	public:
		CCharacterTileProbe(const CCollision &Map, vec2 Pos);
		SCharacterTileContact Sample(int Index, CALLBACK_SWITCHACTIVE pfnSwitchActive, void *pUser, bool IncludeEffects = true) const;
	};

	int GetMoveRestrictions(CALLBACK_SWITCHACTIVE pfnSwitchActive, void *pUser, vec2 Pos, float Distance = 18.0f, int OverrideCenterTileIndex = -1) const;
	int GetMoveRestrictions(vec2 Pos, float Distance = 18.0f) const
	{
		return GetMoveRestrictions(nullptr, nullptr, Pos, Distance);
	}

	int GetTile(int x, int y) const;
	int GetFrontTile(int x, int y) const;
	int Entity(int x, int y, int Layer) const;
	int GetPureMapIndex(float x, float y) const;
	int GetPureMapIndex(vec2 Pos) const { return GetPureMapIndex(Pos.x, Pos.y); }
	// 同步借用碰撞层，遍历期间不可更换或改写图块。起终点按值保存，
	// 即使处理开关或传送时角色位置改变，仍按最初的路线依次交付索引。
	class CMapIndexScan
	{
		const CCollision &m_Collision;
		const vec2 m_Prev;
		const vec2 m_Pos;
		const unsigned m_MaxIndices;
		float m_Distance = 0.0f;
		int m_End = 0;
		int m_Sample = -1;
		int m_Cell = 0;
		int m_LastCell = 0;
		int m_LastAccepted = 0;
		unsigned m_Accepted = 0;
		int m_DestinationCell = -1;
		bool m_DestinationExists = false;
		uint64_t m_SampleEvaluations = 0;
		unsigned m_CellGroups = 0;

		vec2 PositionAt(int Sample) const;
		int CellAt(int Sample);

	public:
		CMapIndexScan(const CCollision &Collision, vec2 PrevPos, vec2 Pos, unsigned MaxIndices = 0);
		bool IsValid() const { return m_End > 0; }
		int EndSampleCount() const { return m_End; }
		vec2 LastPosition() const { return IsValid() ? PositionAt(m_End - 1) : m_Pos; }
		uint64_t SampleEvaluations() const { return m_SampleEvaluations; }
		unsigned CellGroups() const { return m_CellGroups; }

		// 当前位置按原终点截断取格，和沿线最后一个离散样本可能不同。
		int DestinationIndex();
		bool NextAcceptedIndex(int &Index);
		// 只在整段没有有效格子时，补查指定位置的四舍五入索引。
		bool ContainsTile(int Tile, vec2 Fallback);
	};

	std::vector<int> GetMapIndices(vec2 PrevPos, vec2 Pos, unsigned MaxIndices = 0) const;
	int GetMapIndex(vec2 Pos) const;
	bool TileExists(int Index) const;
	bool TileExistsNext(int Index) const;
	vec2 GetPos(int Index) const;
	int GetTileIndex(int Index) const;
	int GetFrontTileIndex(int Index) const;
	int GetTileFlags(int Index) const;
	int GetFrontTileFlags(int Index) const;
	int IsTeleport(int Index) const;
	int IsEvilTeleport(int Index) const;
	bool IsCheckTeleport(int Index) const;
	bool IsCheckEvilTeleport(int Index) const;
	int IsTeleportWeapon(int Index) const;
	int IsTeleportHook(int Index) const;
	int IsTeleCheckpoint(int Index) const;
	bool IsSpeedup(int Index) const;
	int IsTune(int Index) const;
	// 直接查询地图调参层，按 GetMapIndex 截断位置，不包含移动四边形。
	int TuneZoneAt(vec2 Pos) const;
	void GetSpeedup(int Index, vec2 *pDir, int *pForce, int *pMaxSpeed, int *pType) const;
	bool GetActiveSpeedup(int Index, vec2 *pDir, int *pForce, int *pMaxSpeed, int *pType) const;
	int GetSwitchType(int Index) const;
	int GetSwitchNumber(int Index) const;
	int GetSwitchDelay(int Index) const;

	int IsSolid(int x, int y) const;
	bool IsThrough(int x, int y, int OffsetX, int OffsetY, vec2 Pos0, vec2 Pos1) const;
	bool IsHookBlocker(int x, int y, vec2 Pos0, vec2 Pos1) const;
	int IsWallJump(int Index) const;
	int IsNoLaser(int x, int y) const;
	int IsFrontNoLaser(int x, int y) const;

	int IsTimeCheckpoint(int Index) const;
	int IsFrontTimeCheckpoint(int Index) const;

	int MoverSpeed(int x, int y, vec2 *pSpeed) const;
	bool HasHookTeleIns() const;

	const CLayers *Layers() const { return m_pLayers; }
	const CTile *GameLayer() const { return m_pTiles; }
	const CTeleTile *TeleLayer() const { return m_pTele; }
	const CSpeedupTile *SpeedupLayer() const { return m_pSpeedup; }
	const CTile *FrontLayer() const { return m_pFront; }
	const CSwitchTile *SwitchLayer() const { return m_pSwitch; }
	const CTuneTile *TuneLayer() const { return m_pTune; }

	int m_HighestSwitchNumber;

	/**
	 * Index all teleporter types (in, out and checkpoints)
	 * as one consecutive list.
	 *
	 * @param Number is the teleporter number (one less than what is shown in game)
	 * @param Offset picks the n'th occurrence of that teleporter in the map
	 *
	 * @return The coordinates of the teleporter in the map
	 *         or (-1, -1) if not found
	 */
	vec2 TeleAllGet(int Number, size_t Offset) const;

	/**
	 * @param Number is the teleporter number (one less than what is shown in game)
	 * @return The amount of occurrences of that teleporter across all types (in, out, checkpoint)
	 */
	size_t TeleAllSize(int Number) const;

	const std::vector<vec2> &TeleIns(int Number) const { return m_TeleIns.At(Number); }
	const std::vector<vec2> &TeleOuts(int Number) const { return m_TeleOuts.At(Number); }
	const std::vector<vec2> &TeleCheckOuts(int Number) const { return m_TeleCheckOuts.At(Number); }
	const std::vector<vec2> &TeleOthers(int Number) const { return m_TeleOthers.At(Number); }
	const std::vector<vec2> *FindTeleCheckpointOuts(int Checkpoint) const { return m_TeleCheckOuts.AtOrBefore(Checkpoint); }

private:
	struct SQuadHit
	{
		int m_Tile = 0;
		float m_Fraction = 2.0f;
	};
	enum class ELineMode;
	template<ELineMode Mode>
	int TraceLine(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision, int *pTeleNr, bool *pQmQuadIncomplete, const SQuadHit *pKnownHit = nullptr) const;
	const CQmAxiomQuadCollision *SolidQuads() const;
	bool CheckQmAxiomQuadPoint(vec2 Pos) const;
	void VisitQmAxiomQuadTilesImpl(vec2 Pos, void (*pVisit)(const void *, int), const void *pUser) const;
	bool TestTileBox(vec2 Pos, vec2 Size) const;
	template<bool RoundedWithCenter>
	bool HasDeathAtBox(vec2 Center, vec2 FirstOffset) const;
	void PushBoxOutsideQmAxiomQuads(const CQmAxiomSolidSweep &Sweep, vec2 *pPos, vec2 *pVel, vec2 Size, vec2 Elasticity, bool *pGrounded) const;
	void InvalidatePrediction() noexcept;
	uint64_t m_PredictionRevision = 0;
	template<bool Clip>
	int VisitDoorCells(vec2 Pos, vec2 Direction, int End, const auto &Visit) const;
	CDoorLine *m_pDoorLines = nullptr;
	uint64_t m_DoorRevision = 0;
	double m_DoorTime = 0;
	std::unique_ptr<CQmAxiomQuadCollision> m_pQmAxiomQuads;
	bool m_QmAxiomQuadFailed = false;
	int m_QmAxiomRoundStartTick = 0;
	double m_QmAxiomQuadTime = 0;

	CLayers *m_pLayers;

	int m_Width;
	int m_Height;

	CTile *m_pTiles;
	CTeleTile *m_pTele;
	CSpeedupTile *m_pSpeedup;
	CTile *m_pFront;
	CSwitchTile *m_pSwitch;
	CTuneTile *m_pTune;
	CDoorTile *m_pDoor;

	// TILE_TELEIN
	CTelePositionIndex m_TeleIns;
	// TILE_TELEOUT
	CTelePositionIndex m_TeleOuts;
	// TILE_TELECHECKOUT
	CTelePositionIndex m_TeleCheckOuts;
	// TILE_TELEINEVIL, TILE_TELECHECK, TILE_TELECHECKIN, TILE_TELECHECKINEVIL, TILE_TELEINHOOK
	CTelePositionIndex m_TeleOthers;
	bool m_HasHookTeleIns;
};

void ThroughOffset(vec2 Pos0, vec2 Pos1, int *pOffsetX, int *pOffsetY);

// 各预测世界共用地图碰撞，临时推进结束后恢复调用方的时间。
class CQmAxiomQuadTimeScope
{
	CCollision *m_pCollision;
	double m_PreviousTime;

public:
	// 仅保存进入时刻。命中已有预测结果时可以原样离开，避免重建两次移动图层。
	explicit CQmAxiomQuadTimeScope(CCollision *pCollision) :
		m_pCollision(pCollision && pCollision->QmAxiomQuadCollisionEnabled() ? pCollision : nullptr),
		m_PreviousTime(m_pCollision ? m_pCollision->QmAxiomQuadTime() : 0.0) {}
	CQmAxiomQuadTimeScope(CCollision *pCollision, int Tick, int TickSpeed) :
		CQmAxiomQuadTimeScope(pCollision)
	{
		if(m_pCollision)
			m_pCollision->SetQmAxiomQuadTick(Tick, TickSpeed);
	}
	CQmAxiomQuadTimeScope(CCollision &Collision, int Tick, int TickSpeed) :
		CQmAxiomQuadTimeScope(&Collision, Tick, TickSpeed) {}
	~CQmAxiomQuadTimeScope()
	{
		if(m_pCollision && m_pCollision->QmAxiomQuadTime() != m_PreviousTime)
			m_pCollision->SetQmAxiomQuadTime(m_PreviousTime);
	}
	CQmAxiomQuadTimeScope(const CQmAxiomQuadTimeScope &) = delete;
	CQmAxiomQuadTimeScope &operator=(const CQmAxiomQuadTimeScope &) = delete;
};
#endif
