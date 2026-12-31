/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_PREDICTION_GAMEWORLD_H
#define GAME_CLIENT_PREDICTION_GAMEWORLD_H

#include <game/client/prediction/event_queue.h>
#include <game/client/prediction/interactions.h>
#include <game/client/prediction/practice_guns.h>
#include <game/client/prediction/switch_timeline.h>
#include <game/gamecore.h>
#include <game/teamscore.h>

#include <algorithm>
#include <array>
#include <bitset>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

class CCollision;
class CCharacter;
class CCharOrder;
class CDoor;
class CEntity;
class CMapBugs;
class CLaserData;
class CPickup;
class CPickupData;
class CPracticeLight;
class CPredictionRenderFrame;
class CProjectile;
class CProjectileData;

class CGameWorld
{
	// 只在指定模拟步骤内订阅交互，复制世界时不携带观察者。
	CCharacterInteractions *m_pInteractions = nullptr;
	// 服务器按全局拍移动平台。练习暂停、重开和重绑只平移时钟，保留离下一步的间隔。
	int m_MoverPhase = 0;

public:
	class CInteractionScope
	{
		CGameWorld &m_World;
		CCharacterInteractions *m_pPrevious;

	public:
		CInteractionScope(CGameWorld &World, CCharacterInteractions *pInteractions) :
			m_World(World), m_pPrevious(World.m_pInteractions)
		{
			m_World.m_pInteractions = pInteractions;
		}
		~CInteractionScope() { m_World.m_pInteractions = m_pPrevious; }
		CInteractionScope(const CInteractionScope &) = delete;
		CInteractionScope &operator=(const CInteractionScope &) = delete;
	};

	void ObserveInteraction(int From, int To)
	{
		if(m_pInteractions)
			m_pInteractions->Link(From, To);
	}

	void ObserveHookAim(int Id, const CNetObj_PlayerInput &Input)
	{
		// 旁观镜头的输入沿用上次有效方向。移动鼠标不会改变这次判定。
		if(m_pInteractions && !(Input.m_PlayerFlags & PLAYERFLAG_SPEC_CAM))
			m_pInteractions->ObserveHookAim(Id);
	}

	void ObserveWeaponAim(int Id, const CNetObj_PlayerInput &Input)
	{
		if(m_pInteractions && (Input.m_Fire & 1) && !(Input.m_PlayerFlags & PLAYERFLAG_SPEC_CAM))
			m_pInteractions->ObserveWeaponAim(Id);
	}

	enum
	{
		ENTTYPE_PROJECTILE = 0,
		ENTTYPE_LASER,
		ENTTYPE_DOOR,
		ENTTYPE_DRAGGER,
		ENTTYPE_LIGHT,
		ENTTYPE_GUN,
		ENTTYPE_PLASMA,
		ENTTYPE_PICKUP,
		ENTTYPE_FLAG,
		ENTTYPE_CHARACTER,
		NUM_ENTTYPES
	};

	class CEntityIterator
	{
		friend CGameWorld;

		CGameWorld *m_pWorld;
		CEntityIterator *m_pOuter = nullptr;
		CEntity *m_pNext = nullptr;
		CEntity *m_pPendingAge = nullptr;
		bool m_AllowEntityRemoval = false;
		void FinishDeferredAge() noexcept;

	public:
		CEntityIterator(CGameWorld *pWorld, CEntity *pFirstEntity);
		CEntityIterator(CGameWorld *pWorld, int EntityType);
		CEntityIterator(const CEntityIterator &) = delete;
		CEntityIterator &operator=(const CEntityIterator &) = delete;
		~CEntityIterator();
		void AllowEntityRemoval();
		CEntity *Next();
	};

	CWorldCore m_Core;
	CTeamsCore m_Teams;

	CGameWorld();
	CGameWorld(const CGameWorld &) = delete;
	CGameWorld &operator=(const CGameWorld &) = delete;
	~CGameWorld();
	void Init(CCollision *pCollision, CTuningParams *pTuningList, const CMapBugs *pMapBugs);

	struct SCharacterHit
	{
		CCharacter *m_pCharacter;
		float m_Distance;

		// 与 normalize 一样先求倒数再乘，不能改用逐分量除法。
		vec2 NormalizeOffset(vec2 Delta) const { return m_Distance == 0.0f ? vec2(0, 0) : Delta * (1.0f / m_Distance); }
	};
	// 返回调用方缓冲中的命中段。几何和主链顺序在产生伤害、拾取等行为前一次确定。
	std::span<const SCharacterHit> FindCharacters(vec2 Pos, float Radius, SCharacterHit (&aHits)[MAX_CLIENTS]);
	// 优先目标只检查按链查到的首个同 ID 实体。不能证明位于查询上限内时由调用方退回完整查询。
	SCharacterHit FindFirstCharacterInRadius(int ClientId, vec2 Pos, float Radius);
	int FindEntities(vec2 Pos, float Radius, CEntity **ppEnts, int Max, int Type);
	void FreezeCharactersAlongLine(vec2 From, vec2 To, int SwitchNumber);
	CCharacter *IntersectCharacter(vec2 Pos0, vec2 Pos1, float Radius, vec2 &NewPos, const CCharacter *pNotThis = nullptr, int CollideWith = -1, const CCharacter *pThisOnly = nullptr);
	CEntity *IntersectEntity(vec2 Pos0, vec2 Pos1, float Radius, int Type, vec2 &NewPos, const CEntity *pNotThis = nullptr, int CollideWith = -1, const CEntity *pThisOnly = nullptr);
	// 快照、练习和地图预览共享实体构造与所有权，插入顺序由对应实体决定。
	CPracticeGuns m_PracticeGuns;
	void SpawnPlasma(int Id, const CLaserData &Data);
	void SpawnPickup(int Id, const CPickupData &Data);
	void SpawnDragger(int Id, const CLaserData &Data);
	void SpawnDoor(int Id, const CLaserData &Data, bool GeometryOnly);
	CPracticeLight *SpawnLight(vec2 Position, float Rotation, int Length, int Layer, int Number);
	void InsertEntity(CEntity *pEntity, bool Last = false);
	void RemoveEntity(CEntity *pEntity);
	void RemoveCharacter(CCharacter *pChar);
	void RefreshStrongWeakOrder(CCharOrder &Order) const;
	void ReorderCharacters(const CCharOrder &Order);
	void Tick();

	// DDRace
	void ReleaseHooked(int ClientId);

	int m_GameTick;

	// getter for server variables
	int GameTick() const { return m_GameTick; }
	int GameTickSpeed() const { return SERVER_TICK_SPEED; }
	static constexpr int MOVER_INTERVAL = static_cast<int>(static_cast<float>(SERVER_TICK_SPEED) * 0.15f);
	static_assert(MOVER_INTERVAL > 0);
	bool IsMoverTick() const { return (static_cast<int64_t>(m_GameTick) - m_MoverPhase) % MOVER_INTERVAL == 0; }
	void ShiftMoverPhase(int64_t Delta) noexcept
	{
		// 先取余，支持跨越整个 int 范围的正负时差，避免长期平移积累绝对偏移。
		m_MoverPhase = static_cast<int>((m_MoverPhase + MOVER_INTERVAL + Delta % MOVER_INTERVAL) % MOVER_INTERVAL);
	}
	const CCollision *Collision() const { return m_pCollision; }
	CCollision *Collision() { return m_pCollision; }
	CTeamsCore *Teams() { return &m_Teams; }
	const std::vector<SSwitchers> &Switchers() const { return m_Core.m_vSwitchers; }
	void InitSwitchers(int Highest);
	// 仅用于载入或整体平移，借用在下一次模拟或世界复制前结束。
	std::vector<SSwitchers> &EditSwitchers();
	void ApplySwitchState(int Number, int Team, bool Open, int EndTick);
	[[nodiscard]] bool TrySetSwitchState(int Number, int Team, int Type, int Delay);
	CEntity *GetEntity(int Id, int EntityType);

	CCharacter *GetCharacterById(int Id) { return (Id >= 0 && Id < MAX_CLIENTS) ? m_apCharacters[Id] : nullptr; }
	// 与服务器的 GetPlayerChar 对齐。预测死亡时仅保留供镜头和快照恢复使用的角色。
	CCharacter *GetAliveCharacterById(int Id) { return Id >= 0 && Id < MAX_CLIENTS && m_Core.m_apCharacters[Id] ? m_apCharacters[Id] : nullptr; }
	// 按值返回进入循环时的登记集合。循环内可删除角色，访问前仍用 ID 查当前对象。
	CClientIdSet CharacterIds() const { return m_CharacterIds; }

	// 按玩家编号顺序读取本次发布开始时的登记集合。只在回调期间借用当前角色。
	template<typename F>
	void VisitCharacters(const F &Visit) const
	{
		CharacterIds().VisitSnapshot([&](int Id) {
			if(const auto *pCharacter = m_apCharacters[Id])
				Visit(Id, *pCharacter);
		});
	}

	// from gamecontext
	void CreateExplosion(vec2 Pos, int Owner, int Weapon, bool NoDamage, int ActivatedTeam, CClientMask Mask, int Id = -1, EExplosionOrigin Origin = EExplosionOrigin::DEFAULT);

	// for client side prediction
	struct SWorldConfig
	{
		bool m_IsDDRace;
		bool m_IsVanilla;
		bool m_IsFNG;
		bool m_InfiniteAmmo;
		bool m_PredictTiles;
		int m_PredictFreeze;
		bool m_PredictWeapons;
		bool m_PredictDDRace;
		bool m_IsSolo;
		bool m_UseTuneZones;
		bool m_BugDDRaceInput;
		bool m_NoWeakHookAndBounce;
		bool m_PredictEvents;
		bool m_OldLaser;
		bool m_PredictTeleport = false;
		bool m_PredictDeath = false;
		bool m_AutoSwitchWeaponOnPickup = false;
		bool operator==(const SWorldConfig &) const = default;
	} m_WorldConfig{};

	bool m_IsValidCopy;
	CGameWorld *m_pParent;
	CGameWorld *m_pChild;

	int m_LocalClientId = -1;

	// 只在实战快照的补拍和导入期间有效。分支复制不继承本次收包的时钟。
	struct SPlasmaSnapshot
	{
		int m_Connection = -1;
		int m_PreviousTick = -1;
		bool m_Paused = false;
	} m_PlasmaSnapshot;

	bool IsLocalTeam(int OwnerId) const;
	void OnModified() const;
	void NetObjBegin(const CTeamsCore &Teams, int LocalClientId);
	// ForceAdd 跳过本地团队过滤：练习分支要求本体与分身都在场，而 solo 区里客户端
	// 世界只收可碰撞角色，参与者因此可能不在快照世界中。
	void NetCharAdd(int ObjId, CNetObj_Character *pChar, CNetObj_DDNetCharacter *pExtended, int GameTeam, bool IsLocal, bool ForceAdd = false);
	void NetObjAdd(int ObjId, int ObjType, const void *pObjData, const CNetObj_EntityEx *pDataEx);
	void NetObjAdd(int ObjId, const CProjectileData &Data);
	void NetObjAdd(int ObjId, const CPickupData &Data);
	void NetObjAdd(int ObjId, const CLaserData &Data, const CLaserData *pPrevious = nullptr);
	// 指定 TickSpeed 时按本世界的物理时钟裁剪门线，离开时恢复外部时钟。默认沿用当前采样时间。
	void ResetDoorCollision(int TickSpeed = 0);
	// 返回本次快照是否完整重建。失败时已清理实体、索引和门碰撞。
	bool NetObjEnd();
	[[nodiscard]] bool CopyWorld(CGameWorld *pFrom) noexcept;
	// 常规预测以当前事件队列为准，同时同步回快照世界。
	[[nodiscard]] bool CopyWorldKeepingEvents(CGameWorld &From) noexcept;
	[[nodiscard]] bool ForkFastInput(CGameWorld &Regular) noexcept;
	// 外推中的实体或开关可以改变当前画面，却不会回到常规世界改变上一份输入的物理结果。
	enum class EPredictionReuse : uint8_t
	{
		NONE,
		SOURCE_ONLY,
		COMPLETE
	};
	[[nodiscard]] EPredictionReuse FastInputReuse(const CGameWorld &Regular, int FinalTick) const;
	// 物品插值使用连续值数组；快速练习和切换中的旁观视角还需要角色核心。
	[[nodiscard]] bool CaptureRenderFrame(CPredictionRenderFrame &Frame, bool IncludeCharacters = false, bool TrackShots = false) noexcept;
	void CaptureDirectShots(CPredictionRenderFrame &Frame, bool Ahead) const noexcept;
	void CaptureAdvancedShots(CPredictionRenderFrame &Frame) const noexcept;
	// 校验创建模拟副本时的地图，供常规、平滑和延迟输入分支共用。
	bool MatchesPredictionMap(const CGameWorld &From) const;
	bool CanResumePrediction(const CGameWorld &From, int TickSpeed) const;
	[[nodiscard]] bool TryResumePrediction(CGameWorld &From, int TickSpeed) noexcept;
	[[nodiscard]] bool CopyWorldClean(CGameWorld *pFrom) noexcept;
	// 一次提交练习步进和门层。准备失败时保留原分支和原碰撞，成功时按分支时钟重算变化的范围。
	[[nodiscard]] bool CommitPracticeStep(CGameWorld &Stepped, int TickSpeed) noexcept;
	// 平滑与输入对照分支保留全部角色，不发布声音或特效。反卡只保留本地角色。
	[[nodiscard]] bool CopyWorldForSimulation(CGameWorld &From) noexcept;
	// 仅供独立平滑世界使用。没有比较对象或复制失败都撤销旧基线，返回值表示下一拍能否复用。
	[[nodiscard]] bool RefreshSmoothingBaseline(CGameWorld &From, bool Practice);
	void DiscardPrediction(bool KeepEvents = false);
	[[nodiscard]] bool CopyWorldCleanForClient(CGameWorld &From, int ClientId) noexcept;
	[[nodiscard]] bool PredictFreezeCorrection(CGameWorld &From, int ClientId, int Delay, bool Practice);
	// 可选的模拟世界与上一 tick 渲染帧必须一起准备成功，避免镜头和角色取自不同 tick。
	[[nodiscard]] bool PublishPracticeFrame(CPredictionRenderFrame &Frame, CGameWorld *pPredicted) noexcept;
	void AdoptCleanWorld(CGameWorld &Candidate) noexcept;
	// 只接收已建好新角色、已去除服务器炮弹的候选世界。失败时两侧均不变。
	[[nodiscard]] bool AdoptPracticeRebind(CGameWorld &Candidate, SPracticeGunParticipants Previous, SPracticeGunParticipants Next, bool KeepShots = true) noexcept;
	CEntity *FindMatch(int ObjId, int ObjType, const void *pObjData);
	CProjectile *FindMatch(int ObjId, const CProjectileData &Data);
	CPickup *FindMatch(int ObjId, const CPickupData &Data);
	CEntity *FindMatch(int ObjId, const CLaserData &Data);
	void Clear();

	const CTuningParams *TuningList() const { return m_pTuningList; }
	CTuningParams *TuningList() { return m_pTuningList; }
	const CTuningParams *GlobalTuning() const { return &TuningList()[0]; }
	CTuningParams *GlobalTuning() { return &TuningList()[0]; }
	const CTuningParams *GetTuning(int i) const { return &TuningList()[i]; }
	CTuningParams *GetTuning(int i) { return &TuningList()[i]; }

	bool EmulateBug(int Bug) const;

	using CPredictedEvent = ::CPredictedEvent;
	CPredictedEventQueue m_PredictedEvents;

	// 原样登记事件，不执行去重或配置门禁；失败不改已有队列。
	[[nodiscard]] bool TryAppendPredictedEvent(const CPredictedEvent &Event) noexcept;
	void CreatePredictedEvent(const CPredictedEvent &NewEvent);
	// pUnplayedMatch（可空）：确认命中"尚未被预测侧播放"的事件时置 true，
	// 调用方应当场代播，避免预测与快照都不播（声音/特效丢失）。
	bool CheckPredictedEventHandled(const CPredictedEvent &CheckEvent, bool *pUnplayedMatch = nullptr, int *pVisualOwner = nullptr);
	bool CheckPredictedHammerHitHandled(const CPredictedEvent &CheckEvent, bool *pUnplayedMatch = nullptr);
	bool CheckPredictedHammerHitHandledLoose(int AttackerId, vec2 Pos, int Tick, bool *pUnplayedMatch = nullptr, int TargetId = -1);

	void CreatePredictedSound(vec2 Pos, int SoundId, int Id = -1, int HammerFire = -1);
	void CreatePredictedExplosionEvent(vec2 Pos, int Id = -1, int Owner = -1, EExplosionOrigin Origin = EExplosionOrigin::DEFAULT);
	void CreatePredictedHammerHitEvent(vec2 Pos, int Id = -1, int TargetId = -1, int HammerFire = -1);
	void CreatePredictedDamageIndEvent(vec2 Pos, float Angle, int Amount, int Id = -1, int Owner = -1);
	// 本地跳跃和钩子直接反馈，和快照确认共用事件身份。返回 true 时才播放并记录一次。
	// 保留关闭声音时录制 demo 的语义；此路径不受 cl_predict_events 门禁限制。
	[[nodiscard]] bool ClaimImmediateSound(vec2 Pos, int SoundId, int Id);

private:
	CSwitchTimeline m_SwitchTimeline;
	template<typename F>
	void QueryEntities(int Type, F &&Visit);
	template<typename F>
	void QueryArea(int Type, vec2 From, vec2 To, float Radius, F &&Visit);
	template<typename F>
	int CollectRadiusHits(int Type, vec2 Pos, float Radius, int Max, F &&Emit);
	template<typename F>
	void QueryLine(int Type, vec2 From, vec2 To, float Radius, const CEntity *pNotThis, const CEntity *pThisOnly, F &&Emit);
	struct SCharacterGrid;
	void InvalidateCharacterQueries()
	{
		m_QueryOrderValid = false;
		m_pCharacterGrid = nullptr;
		m_pCoreArea = nullptr;
	}
	template<typename T, typename TData>
	T *ClaimLocalMatch(int Type, int Id, const TData &Data, bool IdInUse);
	CEntity *FindIndexed(int Id, int Type);
	void LinkLookup(CEntity *pEnt, bool Last);
	void UnlinkLookup(CEntity *pEnt);
	static size_t LookupSlot(int Id, int Type);

	friend class CEntity;
	friend class CCharacter;
	friend class CPickup;
	// 运动状态只会从静止变到活动。摘链时派生类可能已析构，延迟到下次读取才重新计数。
	mutable std::optional<size_t> m_MovingPickupCount = 0;
	size_t MovingPickupCount() const;
	void PickupStartedMoving(const CPickup &Pickup);
	template<typename T, typename... TArgs>
	T *NewEntity(TArgs &&...Args);
	void RetireEntity(CEntity *pEntity, bool Replacing = false) noexcept;

	// 空槽只保存已完整析构的实体，每个世界按具体类型独立持有。
	struct SFreeSlot
	{
		SFreeSlot *m_pNext;
	};

	struct SSlots
	{
		SFreeSlot *m_pFirst = nullptr;
		size_t m_Count = 0;

		SSlots() = default;
		SSlots(const SSlots &) = delete;
		SSlots &operator=(const SSlots &) = delete;
		~SSlots();
		void Add(void *pStorage) noexcept;
		void *Take() noexcept;
		void Trim(size_t Limit) noexcept;
	};
	std::array<SSlots, NUM_ENTTYPES> m_aFreeSlots;

	struct SEntityList
	{
		CEntity *m_pFirst = nullptr;
		CEntity *m_pLast = nullptr;
		size_t m_Count = 0;
		size_t m_ReusableCount = 0;
		// 链上实体的保留标记与此值相同才存活。正常快照只需翻转一次，无须逐个写入。
		size_t m_PendingRemoval = 0;
		// 仅累计该类型实际完成的延迟阶段次数，独立于暂停、回滚和世界时钟平移。
		int m_SnapAdvance = 0;
		bool m_KeepToken = true;
		void BeginSnapshot() noexcept;
		void Insert(CEntity *pEnt, bool Last) noexcept;
		void Remove(CEntity *pEnt) noexcept;
		static CEntity *DetachForReplacement(CEntity *pEnt, bool KeepToken) noexcept;
	};
	using TEntityLists = std::array<SEntityList, NUM_ENTTYPES>;
	enum class ECopyMode
	{
		LINKED,
		LINKED_KEEP_EVENTS,
		FAST_INPUT,
		SIMULATION,
		CLEAN,
		PRACTICE_STEP,
		CLEAN_FOR_CLIENT
	};
	struct SPreparedCopy;
	template<typename T>
	CEntity *RestoreType(const CGameWorld &From, const SPreparedCopy &Copy, CEntity *pSource, size_t Count) noexcept;
	template<bool Prepare, typename T>
	void TransferType(SPreparedCopy &Copy, const CGameWorld &From) noexcept(!Prepare);
	template<bool Prepare>
	void TransferEntities(SPreparedCopy &Copy, const CGameWorld &From) noexcept(!Prepare);
	bool CanReplaceEntities() const;
	void ClearEntities(const SPreparedCopy *pCopy);
	void RemoveEntities();
	void InvalidateDoorOrder() noexcept;
	void DetachEntityCopy(CEntity *pEnt);
	// 单个实体的替换不影响其他实体回写销毁时间，但从旧集合推得的整段结果不再可续推。
	void InvalidateChildPrediction()
	{
		// 外推中实体增删可能写回快照的销毁时刻，必须重演实际输入。
		// 常规世界没变时还能沿用独立的延迟对照，已撤销的来源绝不能重新启用。
		if(m_FastInputFork && m_PredictionReuse == EPredictionReuse::COMPLETE)
			m_PredictionReuse = EPredictionReuse::SOURCE_ONLY;
		if(m_pChild)
			m_pChild->m_PredictionReuse = EPredictionReuse::NONE;
	}
	void RegisterCharacter(CCharacter *pChar);
	void LinkCharacterHook(CCharacter &Character);
	void ResolvePendingHooks();
	void ResetCharacterIndex();
	bool HasInternalCharacterIndex() const
	{
		const auto &List = m_aEntities[ENTTYPE_CHARACTER];
		return m_CharacterIdsUnique && List.m_Count == List.m_ReusableCount;
	}
	bool TryCopyWorld(CGameWorld &From, ECopyMode Mode, int ClientId = -1) noexcept;
	void PrepareCopy(SPreparedCopy &Copy, const CGameWorld &From);
	void CommitCopy(const CGameWorld &From, SPreparedCopy &Copy, CGameWorld *pParent) noexcept;
	void ResetForReplacement(const CGameWorld &From, const SPreparedCopy *pCopy) noexcept;
	void DetachPrediction() noexcept;
	bool HasCurrentPredictionSource(const CGameWorld &From) const;

	// 外推世界只借用常规世界作为起点，销毁记录仍属于最初的快照实体。
	bool m_FastInputFork = false;
	EPredictionReuse m_PredictionReuse = EPredictionReuse::NONE;
	int m_ResumeSourceTick = 0;
	uint64_t m_CopyCollisionRevision = 0;
	void TrackContactEvent(const CPredictedEvent &Event, const CPredictedEvent *pPrevious);
	std::optional<uint64_t> m_ContactHistory;
	uint64_t m_SyncedEvents = 0;
	uint64_t m_ParentEvents = 0;
	void SyncPredictedEvents(CGameWorld &From);
	bool m_SnapshotUpdateFailed = false;
	bool m_ReadingSnapshot = false;
	// 目标尚未登记时只保留出钩者编号，批量接收快照后再一次性补齐。
	CClientIdSet m_PendingHookLinks;
	CEntityIterator *m_pActiveIterator = nullptr;
	TEntityLists m_aEntities;
	CDoor *m_pDoorOrder = nullptr;
	std::bitset<NUM_ENTTYPES> m_IndexedTypes;
	// 只记录需要从父世界重新同步时间的类型，不跨副本保存实体地址。
	std::bitset<NUM_ENTTYPES> m_ChangedEntityTimes;

	CCharacter *m_apCharacters[MAX_CLIENTS] = {};
	CClientIdSet m_CharacterIds;
	// 角色 ID 唯一且全部在链上时，快照匹配与角色读取共用这张表。
	bool m_CharacterIdsUnique = true;
	// 空间查询按强弱顺序读取，角色位置、半径和碰撞资格始终从当前对象获取。
	bool m_QueryOrderValid = false;
	// 仅在非角色实体的 Tick 阶段借用栈上的筛选表，不随世界复制或跨 tick 复用。
	SCharacterGrid *m_pCharacterGrid = nullptr;
	// 角色阶段改按玩家编号查询。传送、冲刺和逐人量化移动后都要追加当下的新坐标。
	CPlayerAreaIndex *m_pCoreArea = nullptr;

	CCollision *m_pCollision;
	CTuningParams *m_pTuningList = nullptr;
	const CMapBugs *m_pMapBugs = nullptr;

	// 首次建立任一类型的索引时初始化，临时复制世界无需触碰整张表。
	static constexpr size_t NUM_LOOKUP_SLOTS = 512;
	static constexpr size_t MIN_INDEXED_COUNT = 16;
	static constexpr size_t MIN_BATCH_COUNT = 8;
	std::array<CEntity *, NUM_LOOKUP_SLOTS> m_apLookup;
	CEntity *m_apQueryOrder[MAX_CLIENTS];
};

// 直接输入和世界推进可能使同一次按键在重算时落到相邻 tick。限制校正跨度，
// 以免计数器回绕或重置后误认下一锤。
constexpr int QM_HAMMER_CORRECTION_TICKS = 3;

inline bool QmSameHammerPress(const CGameWorld::CPredictedEvent &Existing, const CGameWorld::CPredictedEvent &Event)
{
	const int64_t Delta = static_cast<int64_t>(Event.m_Tick) - Existing.m_Tick;
	return Existing.m_Id == Event.m_Id && Existing.m_HammerFire == Event.m_HammerFire &&
	       Delta >= -QM_HAMMER_CORRECTION_TICKS && Delta <= QM_HAMMER_CORRECTION_TICKS;
}

inline bool QmConfirmPredictedHammerHit(CGameWorld::CPredictedEvent &Event, vec2 Pos, int Tick, bool *pUnplayedMatch)
{
	if(pUnplayedMatch)
		*pUnplayedMatch = !Event.m_Handled;
	Event.m_Handled = true;
	if(!Event.m_ServerConfirmed)
	{
		Event.m_ServerConfirmed = true;
		Event.m_Tick = Tick;
		Event.m_Pos = Pos;
	}
	return true;
}

// pUnplayedMatch（可空）：确认命中"尚未被预测侧播放"的事件时置 true，
// 调用方应当场代播特效（本函数同时把事件标记 handled，预测循环不会再播）。
inline bool QmCheckPredictedHammerHitHandled(std::vector<CGameWorld::CPredictedEvent> &vPredictedEvents, const CGameWorld::CPredictedEvent &CheckEvent, bool *pUnplayedMatch = nullptr)
{
	// 优先核对攻击者和目标，位置漂移更大或缺少归属时由宽松匹配单独处理。
	constexpr float MaxPositionCorrection = 32.0f;
	constexpr float MaxPositionCorrectionSquared = MaxPositionCorrection * MaxPositionCorrection;
	constexpr int MaxTickDifference = SERVER_TICK_SPEED;
	if(!CheckEvent.HasValidPosition() || CheckEvent.m_Id < 0 || CheckEvent.m_ExtraInfo < 0)
		return false;
	auto Closest = vPredictedEvents.end();
	int64_t ClosestTickDifference = MaxTickDifference + 1;
	float ClosestDistanceSquared = 0.0f;
	for(auto It = vPredictedEvents.begin(); It != vPredictedEvents.end(); ++It)
	{
		const int64_t TickDifference = static_cast<int64_t>(CheckEvent.m_Tick) - It->m_Tick;
		if(!It->HasValidPosition() || It->m_EventId != NETEVENTTYPE_HAMMERHIT || CheckEvent.m_EventId != NETEVENTTYPE_HAMMERHIT ||
			(CheckEvent.m_Id >= 0 && It->m_Id != CheckEvent.m_Id) || TickDifference < 0 || TickDifference > MaxTickDifference || It->m_ExtraInfo != CheckEvent.m_ExtraInfo)
			continue;
		if(It->m_ServerConfirmed && TickDifference > 1)
			continue;
		const float DistanceSquared = length_squared(It->m_Pos - CheckEvent.m_Pos);
		if(DistanceSquared > MaxPositionCorrectionSquared)
			continue;
		if(Closest == vPredictedEvents.end() || TickDifference < ClosestTickDifference || (TickDifference == ClosestTickDifference && DistanceSquared < ClosestDistanceSquared))
		{
			Closest = It;
			ClosestTickDifference = TickDifference;
			ClosestDistanceSquared = DistanceSquared;
		}
	}
	if(Closest == vPredictedEvents.end())
		return false;
	return QmConfirmPredictedHammerHit(*Closest, CheckEvent.m_Pos, CheckEvent.m_Tick, pUnplayedMatch);
}

// 快照只带命中位置。推不出攻击者时，必须在同一快照里确认过这次按键的挥锤声，
// 且只消费一个相近的未确认命中。这里的匹配只影响播放，不推断锤醒或命中归属。
inline bool QmCheckPredictedHammerHitHandledLoose(std::vector<CGameWorld::CPredictedEvent> &vPredictedEvents, int AttackerId, vec2 Pos, int Tick, bool *pUnplayedMatch = nullptr, int TargetId = -1)
{
	if(!QmCollision::CanRoundPosition(Pos))
		return false;
	const float MaxCorrection = AttackerId < 0 ? 32.0f : 64.0f;
	auto Closest = vPredictedEvents.end();
	int64_t ClosestTickDifference = SERVER_TICK_SPEED + 1;
	float ClosestDistanceSquared = 0.0f;
	for(auto It = vPredictedEvents.begin(); It != vPredictedEvents.end(); ++It)
	{
		if(It->m_EventId != NETEVENTTYPE_HAMMERHIT || It->m_ServerConfirmed || !It->HasValidPosition() ||
			(AttackerId >= 0 && It->m_Id != AttackerId) || (TargetId >= 0 && It->m_ExtraInfo != TargetId))
			continue;
		const int64_t Delta = static_cast<int64_t>(Tick) - It->m_Tick;
		if(Delta > SERVER_TICK_SPEED || Delta < -QM_HAMMER_CORRECTION_TICKS || (Delta < 0 && (!It->m_Handled || It->m_HammerFire < 0)))
			continue;
		const float DistanceSquared = length_squared(It->m_Pos - Pos);
		if(DistanceSquared > MaxCorrection * MaxCorrection)
			continue;
		if(AttackerId < 0)
		{
			if(It->m_HammerFire < 0 || It->m_Id < 0 || Delta > QM_HAMMER_CORRECTION_TICKS)
				continue;
			if(std::none_of(vPredictedEvents.begin(), vPredictedEvents.end(), [&](const CGameWorld::CPredictedEvent &Sound) {
				   return Sound.m_EventId == NETEVENTTYPE_SOUNDWORLD && Sound.m_ExtraInfo == SOUND_HAMMER_FIRE &&
					  Sound.m_ServerConfirmed && Sound.m_Tick == Tick && QmSameHammerPress(Sound, *It);
			   }))
				continue;
		}
		const int64_t TickDifference = Delta < 0 ? -Delta : Delta;
		if(TickDifference < ClosestTickDifference || (TickDifference == ClosestTickDifference && DistanceSquared < ClosestDistanceSquared))
		{
			Closest = It;
			ClosestTickDifference = TickDifference;
			ClosestDistanceSquared = DistanceSquared;
		}
	}
	if(Closest == vPredictedEvents.end())
		return false;
	return QmConfirmPredictedHammerHit(*Closest, Pos, Tick, pUnplayedMatch);
}

inline bool QmPredictedEventPositionsMatch(int EventId, vec2 ExistingPos, vec2 ConfirmedPos)
{
	if(!QmCollision::CanRoundPosition(ExistingPos) || !QmCollision::CanRoundPosition(ConfirmedPos))
		return false;
	constexpr float SoundMaxPositionCorrection = 96.0f;
	constexpr float ExplosionMaxPositionCorrection = 64.0f;
	constexpr float DamageIndicatorMaxPositionCorrection = 32.0f;
	float MaxPositionCorrection = 0.0f;
	if(EventId == NETEVENTTYPE_SOUNDWORLD)
		MaxPositionCorrection = SoundMaxPositionCorrection;
	else if(EventId == NETEVENTTYPE_EXPLOSION)
		MaxPositionCorrection = ExplosionMaxPositionCorrection;
	else if(EventId == NETEVENTTYPE_DAMAGEIND)
		MaxPositionCorrection = DamageIndicatorMaxPositionCorrection;

	const float DistanceSquared = length_squared(ExistingPos - ConfirmedPos);
	return MaxPositionCorrection == 0.0f ? DistanceSquared == 0.0f : DistanceSquared <= MaxPositionCorrection * MaxPositionCorrection;
}

inline bool QmPredictedEventMatchesForCreation(const CGameWorld::CPredictedEvent &Existing, const CGameWorld::CPredictedEvent &NewEvent)
{
	if(!Existing.HasValidPosition() || !NewEvent.HasValidPosition() || Existing.m_EventId != NewEvent.m_EventId || Existing.m_ExtraInfo != NewEvent.m_ExtraInfo)
		return false;
	if(Existing.m_ExplosionOrigin != NewEvent.m_ExplosionOrigin)
		return false;
	if(NewEvent.m_ExplosionOrigin != EExplosionOrigin::DEFAULT)
		return Existing.m_Id == NewEvent.m_Id && Existing.m_Tick == NewEvent.m_Tick;
	if(Existing.m_HammerFire >= 0 && NewEvent.m_HammerFire >= 0)
		return QmSameHammerPress(Existing, NewEvent);

	// 声音事件由实体和 tick 标识。预测重放同一 tick 时位置可能被校正，
	// 但不能因此再次排队同一份声音。其他效果仍需用位置区分同 tick 内
	// 可能同时发生的多个独立事件（例如散弹爆炸）。
	if(Existing.m_Id == NewEvent.m_Id && Existing.m_Tick == NewEvent.m_Tick)
		return NewEvent.m_EventId == NETEVENTTYPE_SOUNDWORLD || Existing.m_Pos == NewEvent.m_Pos;

	// 服务端事件可能先于本地预测抵达。把这种已播放的无 Id 确认事件
	// 作为短期屏障，避免稍后的预测再次播放同一效果。
	if(!Existing.m_ServerConfirmed || NewEvent.m_Id < 0 || (Existing.m_Id >= 0 && Existing.m_Id != NewEvent.m_Id) || NewEvent.m_Tick < Existing.m_Tick || static_cast<int64_t>(NewEvent.m_Tick) - Existing.m_Tick > 1)
		return false;
	return QmPredictedEventPositionsMatch(NewEvent.m_EventId, Existing.m_Pos, NewEvent.m_Pos);
}

// 锤击创建路径与确认匹配共用原事件身份，先排除无效位置并拓宽 tick 差。
inline bool QmPredictedHammerHitMatchesForCreation(const CGameWorld::CPredictedEvent &Existing, const CGameWorld::CPredictedEvent &Event)
{
	if(!Existing.HasValidPosition() || !Event.HasValidPosition() || Existing.m_EventId != Event.m_EventId || Existing.m_Id != Event.m_Id || Existing.m_ExtraInfo != Event.m_ExtraInfo)
		return false;
	if(Existing.m_HammerFire >= 0 && Event.m_HammerFire >= 0)
		return QmSameHammerPress(Existing, Event);
	if(Existing.m_Tick == Event.m_Tick)
		return true;
	const int64_t TickDifference = static_cast<int64_t>(Event.m_Tick) - Existing.m_Tick;
	return Existing.m_Handled && TickDifference >= 0 && TickDifference <= 1 && QmPredictedEventPositionsMatch(Event.m_EventId, Existing.m_Pos, Event.m_Pos);
}

// pUnplayedMatch（可空）：匹配成功且该预测事件尚未被预测侧播放时置 true，
// 调用方应当场代播一次（本函数同时把事件标记 handled，预测循环不会再播）。
inline bool QmCheckPredictedEventHandled(std::vector<CGameWorld::CPredictedEvent> &vPredictedEvents, const CGameWorld::CPredictedEvent &CheckEvent, bool *pUnplayedMatch = nullptr, int *pVisualOwner = nullptr)
{
	if(!CheckEvent.HasValidPosition())
		return false;
	constexpr int MaxTickDifference = 3 * SERVER_TICK_SPEED;
	auto Closest = vPredictedEvents.end();
	int64_t ClosestTickDifference = MaxTickDifference + 1;
	float ClosestDistanceSquared = 0.0f;
	for(auto It = vPredictedEvents.begin(); It != vPredictedEvents.end(); ++It)
	{
		const int64_t Delta = static_cast<int64_t>(CheckEvent.m_Tick) - It->m_Tick;
		if(!It->HasValidPosition() || It->m_EventId != CheckEvent.m_EventId || Delta > MaxTickDifference || It->m_ExtraInfo != CheckEvent.m_ExtraInfo)
			continue;
		// 已经发声的挥锤可能领先服务器少量 tick。未播放的未来输入不能提前消费。
		if(Delta < 0 && (Delta < -QM_HAMMER_CORRECTION_TICKS || It->m_HammerFire < 0 || !It->m_Handled || It->m_ServerConfirmed))
			continue;
		const int64_t TickDifference = Delta < 0 ? -Delta : Delta;
		if(!QmPredictedEventPositionsMatch(CheckEvent.m_EventId, It->m_Pos, CheckEvent.m_Pos))
			continue;

		const float DistanceSquared = length_squared(It->m_Pos - CheckEvent.m_Pos);
		if(It->m_ServerConfirmed && TickDifference > 1)
			continue;
		// 无 Id 的确认事件只作为服务端先到的短期屏障，不能在数秒内
		// 把同位置的合法连续开火/爆炸误判成重复事件。
		if(It->m_Id < 0 && TickDifference > 1)
			continue;
		// 同一快照中多人在近处挥锤，优先给每次预测各一次确认机会。
		const bool PendingHammer = It->m_HammerFire >= 0 && !It->m_ServerConfirmed && TickDifference <= QM_HAMMER_CORRECTION_TICKS;
		const bool ClosestPendingHammer = Closest != vPredictedEvents.end() && Closest->m_HammerFire >= 0 && !Closest->m_ServerConfirmed && ClosestTickDifference <= QM_HAMMER_CORRECTION_TICKS;
		if(ClosestPendingHammer && !PendingHammer)
			continue;
		// Position is the strongest identity available for snapshot events. Prefer
		// the spatially closest candidate before using recency as a tie-breaker;
		// otherwise a newer but distant event can consume the confirmation and
		// leave the actual predicted effect to play again later.
		if(Closest == vPredictedEvents.end() || (PendingHammer && !ClosestPendingHammer) || DistanceSquared < ClosestDistanceSquared ||
			(DistanceSquared == ClosestDistanceSquared && TickDifference < ClosestTickDifference))
		{
			Closest = It;
			ClosestTickDifference = TickDifference;
			ClosestDistanceSquared = DistanceSquared;
		}
	}

	if(Closest == vPredictedEvents.end())
		return false;
	// QmClient: 确认时事件还没被预测播放（快照先于预测循环轮到它到达），
	// 不能只标记 confirmed 就吞掉——否则预测与快照都不播，声音/特效丢失。
	// 标记 handled 让预测循环跳过，并通过出参通知调用方当场代播一次。
	if(pVisualOwner != nullptr)
		*pVisualOwner = Closest->m_VisualOwner;
	if(pUnplayedMatch != nullptr)
		*pUnplayedMatch = !Closest->m_Handled;
	Closest->m_Handled = true;
	if(Closest->m_ServerConfirmed)
		return true;
	// 重复确认只作为短期屏障。声音和挥锤保存已知来源，否则附近另一角色会再次认领同一条声音。
	Closest->m_ServerConfirmed = true;
	if(Closest->m_EventId != NETEVENTTYPE_SOUNDWORLD && Closest->m_HammerFire < 0)
		Closest->m_Id = -1;
	Closest->m_Tick = CheckEvent.m_Tick;
	Closest->m_Pos = CheckEvent.m_Pos;
	return true;
}

class CCharOrder
{
	std::array<int, MAX_CLIENTS> m_aLastHookSample;

public:
	struct SHookPlayer
	{
		int m_Id;
		const CNetObj_CharacterCore &m_Prev;
		const CNetObj_CharacterCore &m_Cur;
	};

	// 仅供没有强弱编号的旧服。快照及本次队伍关系由调用者借给试算，真实世界不会推进。
	void DetectStrongHook(CGameWorld &World, CTeamsCore &Teams, int LocalId, int PrevTick, int Tick, const SHookPlayer &From, const SHookPlayer &To);
	std::array<int, MAX_CLIENTS> m_Ids; // reverse of the order in the gameworld, since entities will be inserted in reverse
	CCharOrder()
	{
		Reset();
	}
	void Reset()
	{
		m_aLastHookSample.fill(0);
		for(int Id = 0; Id < MAX_CLIENTS; ++Id)
			m_Ids[Id] = Id;
	}
	void GiveStrong(int ClientId)
	{
		const auto It = std::find(m_Ids.begin(), m_Ids.end(), ClientId);
		if(It != m_Ids.end())
			std::rotate(m_Ids.begin(), It, It + 1);
	}
	void GiveWeak(int ClientId)
	{
		const auto It = std::find(m_Ids.begin(), m_Ids.end(), ClientId);
		if(It != m_Ids.end())
			std::rotate(It, It + 1, m_Ids.end());
	}
	bool HasStrongAgainst(int From, int To) const
	{
		for(int i : m_Ids)
		{
			if(i == To)
				return false;
			else if(i == From)
				return true;
		}
		return false;
	}
};

#endif
