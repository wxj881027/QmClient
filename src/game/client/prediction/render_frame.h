#ifndef GAME_CLIENT_PREDICTION_RENDER_FRAME_H
#define GAME_CLIENT_PREDICTION_RENDER_FRAME_H

#include <generated/protocol.h>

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
		return {Core.m_Pos, Core.m_FreezeEnd, Core.m_LiveFrozen};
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
	};
	struct SPickup
	{
		CNetObj_Pickup m_Previous;
		CNetObj_Pickup m_Current;
		int m_SwitchNumber;
		int m_Flags;
	};

	int GameTick() const { return m_GameTick; }
	const std::vector<SProjectile> &Projectiles() const { return m_vProjectiles; }
	const std::vector<CLaserData> &Lasers() const { return m_vLasers; }
	const std::vector<SPickup> &Pickups() const { return m_vPickups; }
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

	int m_GameTick = 0;
	bool m_AwaitingView = false;
	std::vector<SProjectile> m_vProjectiles;
	std::vector<CLaserData> m_vLasers;
	std::vector<SPickup> m_vPickups;
	// 仅快速练习保存角色核心。按主链顺序读取，与旧副本倒序登记时首个同 ID 获胜一致。
	std::vector<SCharacter> m_vCharacters;
};

#endif
