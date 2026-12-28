#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_WATER_HAMMER_INDICATOR_LOGIC_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_WATER_HAMMER_INDICATOR_LOGIC_H

#include "collision_position.h"

#include <base/color.h>

#include <engine/client.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/collision.h>
#include <game/gamecore.h>
#include <game/mapitems.h>

#include <array>
#include <cstdint>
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

struct SQmWaterNameplateInputs
{
	SQmWaterHeldState m_Icons;
	SQmWaterDirectionState m_Direction;
};

inline SQmWaterDirectionState QmWaterSnapshotDirection(int Direction, int Jumped)
{
	return {Direction == -1, (Jumped & 1) != 0, Direction == 1};
}

// 冻结会清零角色快照中的移动输入，仅此时用收到的原始按键补全箭头。
inline SQmWaterDirectionState QmResolveWaterDirection(const int FreezeEnd, const bool LiveFrozen, const int SnapshotDirection, const int SnapshotJumped, const SQmWaterHammerInputState &PreInput)
{
	if((FreezeEnd != 0 || LiveFrozen) && PreInput.m_Received)
		return {PreInput.m_Direction == -1, PreInput.m_Jump != 0, PreInput.m_Direction == 1};
	return QmWaterSnapshotDirection(SnapshotDirection, SnapshotJumped);
}

// 水域卡锤标记的纯判定逻辑，独立于客户端组件，便于单元测试。
inline bool QmIsWaterHammerPenaltyTile(const int Tile)
{
	return Tile == TILE_DEATH || Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE;
}

namespace QmWaterHammer
{
	inline constexpr float RADIUS = CCharacterCore::PhysicalSize() / 3.0f;
	inline constexpr std::array<vec2, 5> OFFSETS = {vec2(0, 0), vec2(-RADIUS, -RADIUS), vec2(RADIUS, -RADIUS), vec2(-RADIUS, RADIUS), vec2(RADIUS, RADIUS)};
}

template<typename F>
inline bool QmSampleWaterHammerPenaltyArea(vec2 Position, F &&IsPenaltyAt)
{
	for(const vec2 Offset : QmWaterHammer::OFFSETS)
	{
		const vec2 Sample = Position + Offset;
		if(!QmCollision::CanRoundPosition(Sample))
			return false;
		if(IsPenaltyAt(Sample))
			return true;
	}
	return false;
}

template<typename TCollision>
inline bool QmIsWaterHammerPenaltyIndex(const TCollision &Collision, int Index)
{
	return QmIsWaterHammerPenaltyTile(Collision.GetTileIndex(Index)) ||
	       QmIsWaterHammerPenaltyTile(Collision.GetFrontTileIndex(Index)) ||
	       QmIsWaterHammerPenaltyTile(Collision.GetSwitchType(Index));
}

// 快速练习按完整碰撞盒自行选取采样点，不能再扩展为水锤指示器的五点区域。
template<typename TCollision>
inline bool QmIsWaterHammerPenaltyAt(const TCollision &Collision, vec2 Sample)
{
	return QmIsWaterHammerPenaltyIndex(Collision, Collision.GetPureMapIndex(Sample)) ||
	       Collision.HasQmAxiomQuadPenalty(Sample);
}

template<typename TCollision>
inline bool QmIsWaterHammerPenaltyArea(const TCollision &Collision, vec2 Position)
{
	const bool CheckQuads = Collision.QmAxiomQuadCollisionEnabled();
	int aChecked[QmWaterHammer::OFFSETS.size()];
	int Count = 0;
	return QmSampleWaterHammerPenaltyArea(Position, [&](vec2 Sample) {
		const int Index = Collision.GetPureMapIndex(Sample);
		int i = 0;
		while(i < Count && aChecked[i] != Index)
			++i;
		if(i == Count)
		{
			aChecked[Count++] = Index;
			if(QmIsWaterHammerPenaltyIndex(Collision, Index))
				return true;
		}
		// 同一瓦片内的角点仍可能跨过动态四边形边界。
		return CheckQuads && Collision.HasQmAxiomQuadPenalty(Sample);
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

// 预输入的最新按键与预测使用的逐 tick 历史用途不同。释放消息也要保留 tick，防止迟到的按下覆盖释放。
class CQmWaterInputs
{
	static_assert(MAX_CLIENTS <= 256);
	std::array<SQmWaterHammerInputState, MAX_CLIENTS> m_aInputs{};
	std::array<uint8_t, MAX_CLIENTS> m_aOwners{};
	int m_Count = 0;

	template<typename TGame>
	static bool Active(const TGame &Game, int Id)
	{
		const auto &Scene = Game.Scene();
		return Scene.HasRelations() ? Scene.Active().Contains(Id) && Scene.Characters().Contains(Id) :
					      Game.m_aClients[Id].m_Active && Game.m_Snap.m_aCharacters[Id].m_Active;
	}

	template<typename TGame>
	static bool CanUseRemote(const TGame &Game, int Id, int Local)
	{
		if(Id == Local || Local < 0 || Local >= MAX_CLIENTS || !Active(Game, Id))
			return false;
		const auto &Scene = Game.Scene();
		const bool LocalActive = Scene.HasRelations() ? Scene.Characters().Contains(Local) : Game.m_Snap.m_aCharacters[Local].m_Active;
		// 预输入需要严格同队，不能用旁观视角、超级队伍或 solo 的透明度规则。
		return LocalActive && !Game.m_aClients[Id].m_Spec && !Game.m_aClients[Local].m_Spec && Game.m_Teams.Team(Id) == Game.m_Teams.Team(Local);
	}

public:
	void Reset()
	{
		for(int i = 0; i < m_Count; ++i)
			m_aInputs[m_aOwners[i]] = {};
		m_Count = 0;
	}

	void Update(const CNetMsg_Sv_PreInput &Message)
	{
		const int Id = Message.m_Owner;
		if(Id < 0 || Id >= MAX_CLIENTS || Message.m_IntendedTick < 0)
			return;
		auto &Input = m_aInputs[Id];
		if(!Input.m_Received)
			m_aOwners[m_Count++] = static_cast<uint8_t>(Id);
		Input.Update(Message);
	}

	template<typename TGame>
	void OnSnapshot(const TGame &Game, bool Online)
	{
		if(!Online)
		{
			Reset();
			return;
		}
		int Kept = 0;
		for(int i = 0; i < m_Count; ++i)
		{
			const int Id = m_aOwners[i];
			if(CanUseRemote(Game, Id, Game.m_Snap.m_LocalClientId))
				m_aOwners[Kept++] = static_cast<uint8_t>(Id);
			else
				m_aInputs[Id] = {};
		}
		m_Count = Kept;
	}

	template<typename TGame, typename TClient>
	SQmWaterNameplateInputs Read(const TGame &Game, const TClient &Client, const CConfig &Config, int Id,
		SQmWaterHeldState Requested, bool ShowDirection, bool PlayerLocal) const
	{
		SQmWaterNameplateInputs Result;
		const bool Mark = Requested.m_Hammer || Requested.m_Hook;
		if(Id < 0 || Id >= MAX_CLIENTS || (!Mark && !ShowDirection))
			return Result;

		const auto State = Client.State();
		const int Dummy = Config.m_ClDummy;
		const int Local = Game.m_Snap.m_LocalClientId;
		const bool OtherSlot = Id == Game.m_aLocalIds[!Dummy];
		const bool Controls = ShowDirection && State != IClient::STATE_DEMOPLAYBACK && (OtherSlot || PlayerLocal);
		const bool SnapshotDirection = ShowDirection && !Controls;
		if(Controls)
		{
			// 箭头取实际控制槽，卡锤/卡钩取下方保留的分身或自动锤输入，两者不能互换。
			const auto &Input = Game.m_Controls.m_aInputData[OtherSlot ? !Dummy : Dummy];
			Result.m_Direction = {Input.m_Direction == -1, Input.m_Jump == 1, Input.m_Direction == 1};
		}
		else if(ShowDirection)
		{
			const auto &Cur = Game.m_Snap.m_aCharacters[Id].m_Cur;
			Result.m_Direction = QmWaterSnapshotDirection(Cur.m_Direction, Cur.m_Jumped);
		}

		if(State != IClient::STATE_ONLINE || Local < 0 || Local >= MAX_CLIENTS || (!Mark && !SnapshotDirection))
			return Result;
		const auto &Pre = m_aInputs[Id];
		if(!Pre.m_Received && (!Mark || (Id != Local && !OtherSlot)))
			return Result;

		const auto &Player = Game.m_aClients[Id];
		if(Player.m_FreezeEnd == 0 && !Player.m_LiveFrozen)
			return Result;

		const bool Own = Id == Local || (OtherSlot && Client.DummyConnected());
		const bool ShowHeld = Mark && QmWaterInputScopeAllows(static_cast<EQmWaterInputScope>(Config.m_QmWaterInputScope), Own);
		const bool Remote = Pre.m_Received && (SnapshotDirection || (ShowHeld && !Own)) && CanUseRemote(Game, Id, Local);
		if(SnapshotDirection && Remote)
		{
			const auto &Cur = Game.m_Snap.m_aCharacters[Id].m_Cur;
			Result.m_Direction = QmResolveWaterDirection(Player.m_FreezeEnd, Player.m_LiveFrozen, Cur.m_Direction, Cur.m_Jumped, Pre);
		}
		if(!ShowHeld || (Own ? !Active(Game, Id) || Player.m_Spec : !Remote))
			return Result;

		const CNetObj_PlayerInput *pLocalInput = nullptr;
		if(Id == Local)
			pLocalInput = &Game.m_Controls.m_aInputData[Dummy];
		else if(Own)
			pLocalInput = Config.m_ClDummyHammer ? &Game.m_HammerInput : &Game.m_DummyInput;
		if(Requested.m_Hammer)
			Result.m_Icons.m_Hammer = QmShouldMarkWaterHammer(Player.m_FreezeEnd, Player.m_LiveFrozen, Game.Scene().Character(Id).m_Cur.m_Weapon, Pre, pLocalInput);
		if(Requested.m_Hook)
			Result.m_Icons.m_Hook = QmShouldMarkWaterHook(Player.m_FreezeEnd, Player.m_LiveFrozen, Pre, pLocalInput);
		return Result;
	}
};

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_WATER_HAMMER_INDICATOR_LOGIC_H
