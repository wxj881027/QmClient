#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_WATER_HAMMER_INDICATOR_LOGIC_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_WATER_HAMMER_INDICATOR_LOGIC_H

#include "collision_position.h"

#include <base/color.h>

#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/collision.h>
#include <game/gamecore.h>
#include <game/mapitems.h>

#include <optional>

enum class EQmWaterInputScope
{
	OWN = 0,
	OTHERS,
	ALL,
};

inline bool QmWaterInputScopeAllows(EQmWaterInputScope Scope, bool IsOwn)
{
	switch(Scope)
	{
	case EQmWaterInputScope::OWN: return IsOwn;
	case EQmWaterInputScope::OTHERS: return !IsOwn;
	case EQmWaterInputScope::ALL: return true;
	}
	return false;
}

struct SQmWaterHeldState
{
	bool m_Hammer = false;
	bool m_Hook = false;

	SQmWaterHeldState VisibleIcons(bool ShowHammer, bool ShowHook) const
	{
		return {m_Hammer && ShowHammer, m_Hook && ShowHook};
	}

	std::optional<ColorRGBA> HighlightColor(unsigned HammerColor, unsigned HookColor) const
	{
		if(!m_Hammer && !m_Hook)
			return std::nullopt;

		// 同时卡锤和卡钩时，整个角色优先使用卡锤的按下颜色。
		return color_cast<ColorRGBA>(ColorHSLA(m_Hammer ? HammerColor : HookColor));
	}
};

// 皮肤和名牌使用同一个总开关，图标筛选只影响名牌和预览。
struct SQmWaterInputDisplay
{
	bool m_ColorSkin = false;
	SQmWaterHeldState m_Icons;

	bool HasIcons() const { return m_Icons.m_Hammer || m_Icons.m_Hook; }

	static SQmWaterInputDisplay Resolve(const CConfig &Config)
	{
		if(!Config.m_QmWaterHammerHighlight)
			return {};
		return {
			Config.m_QmWaterInputSkinColor != 0,
			{Config.m_QmWaterInputIcons && Config.m_QmWaterHammerIcon,
				Config.m_QmWaterInputIcons && Config.m_QmWaterHookIcon},
		};
	}
};

struct SQmWaterHammerInputState
{
	bool m_Received = false;
	int m_WantedWeapon = 0;
	int m_Fire = 0;
	int m_Hook = 0;
	int m_Direction = 0;
	int m_Jump = 0;
	int m_IntendedTick = -1;

	void Update(const CNetMsg_Sv_PreInput &Message)
	{
		// 预输入不定期广播；保持按住状态，并忽略迟到的旧输入。
		if(Message.m_IntendedTick < 0 || (m_Received && Message.m_IntendedTick < m_IntendedTick))
			return;
		m_Received = true;
		m_WantedWeapon = Message.m_WantedWeapon;
		m_Fire = Message.m_Fire;
		m_Hook = Message.m_Hook;
		m_Direction = Message.m_Direction;
		m_Jump = Message.m_Jump;
		m_IntendedTick = Message.m_IntendedTick;
	}
};

struct SQmWaterDirectionState
{
	bool m_Left = false;
	bool m_Jump = false;
	bool m_Right = false;
};

// 冻结会清零角色快照中的移动输入，仅此时用收到的原始按键补全箭头。
inline SQmWaterDirectionState QmResolveWaterDirection(const int FreezeEnd, const bool LiveFrozen, const int SnapshotDirection, const int SnapshotJumped, const SQmWaterHammerInputState &PreInput)
{
	if((FreezeEnd != 0 || LiveFrozen) && PreInput.m_Received)
		return {PreInput.m_Direction == -1, PreInput.m_Jump != 0, PreInput.m_Direction == 1};
	return {SnapshotDirection == -1, (SnapshotJumped & 1) != 0, SnapshotDirection == 1};
}

// 水域卡锤标记的纯判定逻辑，独立于客户端组件，便于单元测试。
inline bool QmIsWaterHammerPenaltyTile(const int Tile)
{
	return Tile == TILE_DEATH || Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE;
}

template<typename F>
inline bool QmSampleWaterHammerPenaltyArea(vec2 Position, F &&IsPenaltyAt)
{
	if(!QmCollision::CanRoundPosition(Position))
		return false;
	const float Radius = CCharacterCore::PhysicalSize() / 3.0f;
	const vec2 aSamples[] = {{0, 0}, {-Radius, -Radius}, {Radius, -Radius}, {-Radius, Radius}, {Radius, Radius}};
	for(const vec2 Offset : aSamples)
	{
		const vec2 Sample = Position + Offset;
		if(!QmCollision::CanRoundPosition(Sample))
			return false;
		if(IsPenaltyAt(Sample))
			return true;
	}
	return false;
}

inline bool QmIsWaterHammerPenaltyAt(const CCollision &Collision, vec2 Sample)
{
	const int MapIndex = Collision.GetPureMapIndex(Sample);
	return QmIsWaterHammerPenaltyTile(Collision.GetTileIndex(MapIndex)) ||
	       QmIsWaterHammerPenaltyTile(Collision.GetFrontTileIndex(MapIndex)) ||
	       QmIsWaterHammerPenaltyTile(Collision.GetSwitchType(MapIndex)) ||
	       Collision.HasQmAxiomQuadPenalty(Sample);
}

inline bool QmIsWaterHammerPenaltyArea(const CCollision &Collision, vec2 Position)
{
	return QmSampleWaterHammerPenaltyArea(Position, [&Collision](vec2 Sample) {
		return QmIsWaterHammerPenaltyAt(Collision, Sample);
	});
}

// 按角色实际冻结状态判断，避免仅接触水域边缘时提前高亮。
inline bool QmShouldMarkWaterHammer(const int FreezeEnd, const bool LiveFrozen, const bool HammerRequested, const bool FireHeld)
{
	const bool Frozen = FreezeEnd != 0 || LiveFrozen;
	return Frozen && HammerRequested && FireHeld;
}

inline bool QmShouldMarkWaterHammer(const int FreezeEnd, const bool LiveFrozen, const int CurrentWeapon, const SQmWaterHammerInputState &PreInput, const CNetObj_PlayerInput *pLocalInput)
{
	if(!pLocalInput && !PreInput.m_Received)
		return false;

	// 本地保留的分身输入优先，避免依赖切换角色后未重新广播的预输入。
	const int WantedWeapon = pLocalInput ? pLocalInput->m_WantedWeapon : PreInput.m_WantedWeapon;
	const int Fire = pLocalInput ? pLocalInput->m_Fire : PreInput.m_Fire;
	const bool HammerRequested = WantedWeapon == WEAPON_HAMMER + 1 || CurrentWeapon == WEAPON_HAMMER;
	return QmShouldMarkWaterHammer(FreezeEnd, LiveFrozen, HammerRequested, (Fire & 1) != 0);
}

// 卡钩按持有输入判断，不使用钩索伸出状态，避免收钩后仍按住时漏报。
inline bool QmShouldMarkWaterHook(const int FreezeEnd, const bool LiveFrozen, const SQmWaterHammerInputState &PreInput, const CNetObj_PlayerInput *pLocalInput)
{
	if(!pLocalInput && !PreInput.m_Received)
		return false;

	const int Hook = pLocalInput ? pLocalInput->m_Hook : PreInput.m_Hook;
	return (FreezeEnd != 0 || LiveFrozen) && Hook != 0;
}

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_WATER_HAMMER_INDICATOR_LOGIC_H
