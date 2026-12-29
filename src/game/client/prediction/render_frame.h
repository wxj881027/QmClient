#ifndef GAME_CLIENT_PREDICTION_RENDER_FRAME_H
#define GAME_CLIENT_PREDICTION_RENDER_FRAME_H

#include "shot_interval.h"

#include <generated/protocol.h>

#include <game/client/client_scene_time.h>
#include <game/client/laser_data.h>
#include <game/client/projectile_data.h>
#include <game/gamecore.h>

#include <vector>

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

	const CCharacterCore *FindCharacterCore(int ClientId) const
	{
		if(ClientId >= 0 && ClientId < MAX_CLIENTS)
			for(const auto &Character : m_vCharacters)
				if(Character.m_Id == ClientId)
					return &Character.m_Core;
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
		CCharacterCore m_Core;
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
	// 仅快速练习保存角色核心。按主链顺序读取，与旧副本倒序登记时首个同 ID 获胜一致。
	std::vector<SCharacter> m_vCharacters;
};

#endif
