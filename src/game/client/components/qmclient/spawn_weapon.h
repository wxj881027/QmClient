#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SPAWN_WEAPON_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SPAWN_WEAPON_H

#include <generated/protocol.h>

#include <cstdint>

// 每个连接只在首次出生或确认死亡后选择一次。快照缺失、退出旁观和切换视角均不能重新启用。
class CQmSpawnWeapon
{
	enum class EState
	{
		WAIT_FOR_REMOVAL,
		WAIT_FOR_SPAWN,
		SELECTING,
		DONE,
	};

	EState m_State = EState::WAIT_FOR_SPAWN;
	int m_WantedWeapon = 0;
	int64_t m_Deadline = 0;

	static bool OwnsWeapon(int WantedWeapon, const CNetObj_DDNetCharacter *pExtended)
	{
		if(WantedWeapon < WEAPON_HAMMER + 1 || WantedWeapon > WEAPON_LASER + 1)
			return false;
		// 没有扩展快照的旧服务器只尝试标准出生装备。
		if(!pExtended)
			return WantedWeapon <= WEAPON_GUN + 1;
		constexpr int s_aFlags[] = {CHARACTERFLAG_WEAPON_HAMMER, CHARACTERFLAG_WEAPON_GUN, CHARACTERFLAG_WEAPON_SHOTGUN, CHARACTERFLAG_WEAPON_GRENADE, CHARACTERFLAG_WEAPON_LASER};
		return (pExtended->m_Flags & s_aFlags[WantedWeapon - 1]) != 0 && !(pExtended->m_Flags & CHARACTERFLAG_WEAPON_NINJA);
	}

public:
	void Cancel()
	{
		m_State = EState::DONE;
		m_WantedWeapon = 0;
	}

	void OnDeath(int Tick, int TickSpeed, bool HasCharacter)
	{
		// 死亡消息可能早于移除旧角色的快照，也可能晚于它。
		m_State = HasCharacter ? EState::WAIT_FOR_REMOVAL : EState::WAIT_FOR_SPAWN;
		m_Deadline = (int64_t)Tick + TickSpeed;
		m_WantedWeapon = 0;
	}

	void OnSnapshot(int Tick, int TickSpeed, int Config, const CNetObj_Character *pCharacter, const CNetObj_DDNetCharacter *pExtended, CNetObj_PlayerInput &Input)
	{
		if(m_State == EState::WAIT_FOR_REMOVAL)
		{
			if(Tick >= m_Deadline)
				Cancel();
			else if(!pCharacter)
				m_State = EState::WAIT_FOR_SPAWN;
			return;
		}
		if(m_State == EState::SELECTING)
		{
			if(!pCharacter || Tick >= m_Deadline || Config != m_WantedWeapon || pCharacter->m_Weapon == m_WantedWeapon - 1 ||
				pCharacter->m_Weapon == WEAPON_NINJA || !OwnsWeapon(m_WantedWeapon, pExtended))
				Cancel();
			return;
		}
		if(m_State != EState::WAIT_FOR_SPAWN || !pCharacter)
			return;

		Cancel();
		if(!OwnsWeapon(Config, pExtended) || pCharacter->m_Weapon == WEAPON_NINJA || (Input.m_Fire & 1))
			return;

		// 直接选枪是持续值。这里仅撤销上一条命的选择，死亡后的按键会提前取消本次请求。
		Input.m_WantedWeapon = 0;
		if(pCharacter->m_Weapon == Config - 1)
			return;
		m_State = EState::SELECTING;
		m_WantedWeapon = Config;
		// 服务器不会立即处理新角色的第一份输入，允许请求随正常输入保留至多四分之一秒。
		m_Deadline = (int64_t)Tick + TickSpeed / 4;
	}

	bool Selecting() const { return m_State == EState::SELECTING; }
	bool Done() const { return m_State == EState::DONE; }

	// 仅改写当前受控角色的输入副本。原始按键、分身复制和菜单重置均不持有自动选择。
	void Apply(CNetObj_PlayerInput &Output, int Config, int Tick, bool GoresHammerCycle)
	{
		if(!Selecting())
			return;
		if(Config != m_WantedWeapon || Tick >= m_Deadline || Output.m_WantedWeapon != 0 ||
			(Output.m_Fire & 1) || (GoresHammerCycle && m_WantedWeapon == WEAPON_HAMMER + 1))
		{
			Cancel();
			return;
		}
		Output.m_WantedWeapon = m_WantedWeapon;
	}
};

#endif
