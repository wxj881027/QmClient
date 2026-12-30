#ifndef GAME_CLIENT_PREDICTION_RENDER_FRAME_H
#define GAME_CLIENT_PREDICTION_RENDER_FRAME_H

#include "shot_interval.h"

#include <generated/protocol.h>

#include <game/client/client_scene_time.h>
#include <game/client/laser_data.h>
#include <game/client/projectile_data.h>
#include <game/gamecore.h>

#include <array>
#include <bitset>
#include <vector>

// 只发布上一拍的连续运动和持有武器。切换主控或从同拍快照接续后，
// Gores 仍按上一拍的持有状态判断武器循环，不读取新角色的弹药或计时器。
struct SPreviousPrediction : public CCharacterCore::SMotion
{
	std::array<bool, NUM_WEAPONS> m_aHasWeapon{};

	static SPreviousPrediction Capture(const CCharacterCore &Core)
	{
		SPreviousPrediction Result{Core.Motion()};
		for(int Weapon = 0; Weapon < NUM_WEAPONS; ++Weapon)
			Result.m_aHasWeapon[Weapon] = Core.m_aWeapons[Weapon].m_Got;
		return Result;
	}

	void ReadPaused(const CNetObj_CharacterCore &Snapshot)
	{
		// 暂停快照没有背包。只更新运动字段，恢复时继续使用同一份武器信息。
		CCharacterCore Core{};
		Core.Read(&Snapshot);
		static_cast<CCharacterCore::SMotion &>(*this) = Core.Motion();
	}
};

// 常规预测末 tick 只有平滑校正读取坐标，快速输入下的武器与皮肤读取冻结状态。
// 之后的视觉外推可以覆盖渲染核心，不能同时覆盖这三个常规结果。
struct SRegularPrediction
{
	vec2 m_Pos = vec2(0, 0);
	int m_FreezeEnd = 0;
	bool m_LiveFrozen = false;

	static SRegularPrediction Capture(const CCharacterCore &Core)
	{
		const auto Effects = SSceneCharacterEffects::Capture(Core);
		return {Core.m_Pos, Effects.m_FreezeEnd, Effects.m_LiveFrozen};
	}
};

// 角色核心、上一拍的插值起点、常规预测终点分别连续存储。公布后不再依赖模拟世界，
// 批量读写其中一列时也不经过客户端的皮肤、文字和账号信息。
class CPlayerPredictions
{
public:
	enum class EHistory
	{
		RESET, // 重生、换视角或跳拍
		KEEP, // 同一拍重新收到快照
		SHIFT, // 推进一拍
	};

	CCharacterCore &Current(int Id) { return m_aCurrent[Id]; }
	const CCharacterCore &Current(int Id) const { return m_aCurrent[Id]; }
	SPreviousPrediction &Previous(int Id) { return m_aPrevious[Id]; }
	const SPreviousPrediction &Previous(int Id) const { return m_aPrevious[Id]; }
	const SRegularPrediction &Regular(int Id) const { return m_aaRegular[Id][m_RegularSlot[Id]]; }

	// 常规末拍与轨迹一起采集。外推分支建立成功才切换读槽。若中途返回，
	// 本批的写槽不对外可见，没出现的角色也不会换回更早的旧记录。
	class CRegularBatch
	{
		CPlayerPredictions &m_Owner;
		std::bitset<MAX_CLIENTS> m_Written;

	public:
		explicit CRegularBatch(CPlayerPredictions &Owner) :
			m_Owner(Owner) {}
		CRegularBatch(const CRegularBatch &) = delete;
		CRegularBatch &operator=(const CRegularBatch &) = delete;

		void Capture(int Id, const CCharacterCore &Core)
		{
			m_Owner.m_aaRegular[Id][!m_Owner.m_RegularSlot[Id]] = SRegularPrediction::Capture(Core);
			m_Written[Id] = true;
		}

		void Publish()
		{
			m_Owner.m_RegularSlot ^= m_Written;
			m_Written.reset();
		}
	};

	vec2 Interpolate(int Id, float Intra) const
	{
		return mix(Previous(Id).m_Pos, Current(Id).m_Pos, Intra);
	}

	void PublishSnapshot(int Id, const CCharacterCore &Core, EHistory History)
	{
		if(History == EHistory::SHIFT)
			Previous(Id) = SPreviousPrediction::Capture(Current(Id));
		Current(Id) = Core.DetachedCopy();
		if(History == EHistory::RESET)
			Previous(Id) = SPreviousPrediction::Capture(Core);
		m_aaRegular[Id][m_RegularSlot[Id]] = SRegularPrediction::Capture(Core);
	}

	void Reset(int Id)
	{
		// 槽位可能被另一名玩家复用，核心的 Reset 不清空背包和调参。
		Current(Id) = {};
		Current(Id).Reset();
		Previous(Id) = {};
		m_aaRegular[Id] = {};
	}

private:
	std::array<CCharacterCore, MAX_CLIENTS> m_aCurrent{};
	std::array<SPreviousPrediction, MAX_CLIENTS> m_aPrevious;
	std::array<std::array<SRegularPrediction, 2>, MAX_CLIENTS> m_aaRegular;
	std::bitset<MAX_CLIENTS> m_RegularSlot;
};

// 上一 tick 只发布插值和爆炸归属所需的值。快照实体销毁、复用或更换世界后仍能独立读取。
class CPredictionRenderFrame
{
	friend class CGameWorld;

public:
	struct SProjectile
	{
		int m_Id;
		CProjectileData m_Data;
		bool operator==(const SProjectile &) const = default;
	};
	struct SPickup
	{
		CNetObj_Pickup m_Previous;
		CNetObj_Pickup m_Current;
		int m_SwitchNumber;
		int m_Flags;
	};

	int GameTick() const { return m_GameTick; }
	bool CanRetainPrevious(int Tick) const
	{
		return !m_AwaitingView && (static_cast<int64_t>(m_GameTick) + 1 == Tick || m_GameTick == Tick);
	}

	// 快照已经包含本拍全部实体。只需要记录 T 到 T+1 的直接开火，不重复推进已确认的实体。
	void UseSnapshotBase()
	{
		if(m_Shots == EShots::BASE)
			m_Shots = EShots::SNAPSHOT;
	}
	const std::vector<SProjectile> &Projectiles() const { return m_vProjectiles; }
	const std::vector<CLaserData> &Lasers() const { return m_vLasers; }
	const std::vector<SPickup> &Pickups() const { return m_vPickups; }

	// 只有完整匹配当前物品时钟的一对状态才能混合。反延迟配置若将物品留在更早的 tick，沿用原始值帧。
	template<typename FSelect, typename FProjectile, typename FLaser>
	void VisitShots(int ItemTick, bool Ahead, bool PredictProjectiles, FSelect &&Selected, FProjectile &&Projectile, FLaser &&Laser) const
	{
		const bool Paired = m_Shots == EShots::READY && static_cast<int64_t>(m_GameTick) + 1 == ItemTick;
		const bool FromSnapshot = m_Shots == EShots::SNAPSHOT_PREVIEW && m_GameTick == ItemTick && Ahead;
		const auto Phase = [&](int Owner) {
			const auto Chosen = Selected(Owner);
			// 已确认的快照只有一个新生区间，存放在直接射击的第一段。
			if(FromSnapshot)
				return Chosen == EShotPhase::AHEAD ? EShotPhase::REGULAR : EShotPhase::BASE;
			return Chosen;
		};
		if((Paired || FromSnapshot) && PredictProjectiles)
			m_ProjectileStep.Visit(m_vProjectiles, Paired && Ahead, [&](const SProjectile &Shot) { return Phase(Shot.m_Data.m_Owner); }, Projectile);
		else
			for(const auto &Shot : m_vProjectiles)
				Projectile(Shot);
		if(Paired || FromSnapshot)
			m_LaserStep.Visit(m_vLasers, Paired && Ahead, [&](const CLaserData &Shot) { return Phase(Shot.m_Owner); }, Laser);
		else
			for(const auto &Shot : m_vLasers)
				Laser(Shot);
	}

	// 两个连接可能停在同一 tick。采集上一帧时本轮模拟尚未完成，只有整轮成功才确认新视角。
	void BeginViewChange() { m_AwaitingView = true; }
	void ConfirmView() { m_AwaitingView = false; }
	[[nodiscard]] bool DiscardUnpublishedView(bool Practice)
	{
		if(!m_AwaitingView)
			return false;
		m_AwaitingView = false;
		if(Practice)
			return false;
		Clear();
		return true;
	}

	const SPreviousPrediction *FindPreviousCharacter(int ClientId) const
	{
		if(ClientId >= 0 && ClientId < MAX_CLIENTS)
			for(const auto &Character : m_vCharacters)
				if(Character.m_Id == ClientId)
					return &Character.m_Previous;
		return nullptr;
	}

	void Clear()
	{
		m_AwaitingView = false;
		m_GameTick = 0;
		ResetShots(false);
		m_vProjectiles.clear();
		m_vLasers.clear();
		m_vPickups.clear();
		m_vCharacters.clear();
	}

private:
	struct SCharacter
	{
		int m_Id;
		SPreviousPrediction m_Previous;
	};

	enum class EShots
	{
		NONE,
		BASE,
		DIRECT,
		ADVANCED,
		READY,
		SNAPSHOT,
		SNAPSHOT_PREVIEW,
	};
	EShots m_Shots = EShots::NONE;
	CShotInterval<SProjectile> m_ProjectileStep;
	CShotInterval<CLaserData> m_LaserStep;

	void ResetShots(bool Track)
	{
		if(m_Shots != EShots::NONE)
		{
			m_ProjectileStep.Clear();
			m_LaserStep.Clear();
		}
		m_Shots = Track ? EShots::BASE : EShots::NONE;
	}

	int m_GameTick = 0;
	bool m_AwaitingView = false;
	std::vector<SProjectile> m_vProjectiles;
	std::vector<CLaserData> m_vLasers;
	std::vector<SPickup> m_vPickups;
	// 仅快速练习保存角色插值起点。按主链顺序读取，与旧副本倒序登记时首个同 ID 获胜一致。
	std::vector<SCharacter> m_vCharacters;
};

#endif
