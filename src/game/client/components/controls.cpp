/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "controls.h"

#include <base/dbg.h>
#include <base/math.h>
#include <base/mem.h>
#include <base/vmath.h>

#include <engine/client.h>
#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/components/camera.h>
#include <game/client/components/chat.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/input_state.h>
#include <game/client/components/scoreboard.h>
#include <game/client/gameclient.h>
#include <game/collision.h>
#include <game/localization.h>

#include <algorithm>

CControls::CControls()
{
	mem_zero(&m_aLastData, sizeof(m_aLastData));
	std::fill(std::begin(m_aMouseOnAction), std::end(m_aMouseOnAction), false);
	std::fill(std::begin(m_aMousePos), std::end(m_aMousePos), vec2(0.0f, 0.0f));
	std::fill(std::begin(m_aMousePosOnAction), std::end(m_aMousePosOnAction), vec2(0.0f, 0.0f));
	std::fill(std::begin(m_aTargetPos), std::end(m_aTargetPos), vec2(0.0f, 0.0f));
	std::fill(std::begin(m_aMouseInputType), std::end(m_aMouseInputType), EMouseInputType::ABSOLUTE);
	std::fill(std::begin(m_aShowWeaponTrajectory), std::end(m_aShowWeaponTrajectory), 0);
}

void CControls::OnReset()
{
	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		m_aSpawnWeapon[Dummy] = {};
		m_aLastSpawnWeapon[Dummy] = 0;
		ResetInput(Dummy, EHookReset::RELEASE_HELD, true);
		m_aFastInput[Dummy] = m_aInputData[Dummy];
	}

	std::fill(std::begin(m_aAmmoCount), std::end(m_aAmmoCount), 0);

	m_LastSendTime = 0;
}

void CControls::ResetInput(int Dummy, EHookReset HookReset, bool RebaseCounters)
{
	CancelQpi(Dummy);
	if(RebaseCounters)
		m_aQpi[Dummy] = {};
	m_aFastInputHookAction[Dummy] = false;
	m_aFastInputFireAction[Dummy] = false;
	ResetHeldInput(m_aLastData[Dummy], m_aInputData[Dummy], HookReset, RebaseCounters);

	m_aInputDirectionLeft[Dummy] = 0;
	m_aInputDirectionRight[Dummy] = 0;
}

void CControls::CancelQpi(int Slot)
{
	m_CopyQpi = false;
	if(!m_aQpi[Slot].Sampling())
		return;
	m_aQpi[Slot].Cancel();
	m_aMouseOnAction[Slot] = false;
	m_aMousePosOnAction[Slot] = vec2(0, 0);
}

void CControls::OnRelease()
{
	ClearPressMotion();
	for(int Slot = 0; Slot < NUM_DUMMIES; ++Slot)
		CancelQpi(Slot);
}

void CControls::OnPlayerDeath()
{
	CancelQpi(g_Config.m_ClDummy);
	std::fill(std::begin(m_aAmmoCount), std::end(m_aAmmoCount), 0);
}

void CControls::OnDummySwap()
{
	CancelQpi(!g_Config.m_ClDummy);
	for(auto &SpawnWeapon : m_aSpawnWeapon)
		SpawnWeapon.Cancel();
}

bool CControls::CanSelectSpawnWeapon() const
{
	const auto &Snap = GameClient()->m_Snap;
	const int Id = Snap.m_LocalClientId;
	if(!g_Config.m_QmSpawnWeapon || Client()->State() != IClient::STATE_ONLINE || Id < 0 || Id >= MAX_CLIENTS ||
		GameClient()->m_FastPractice.Enabled() || GameClient()->ReplaySessionStatus().ViewMode())
		return false;
	// 0.7 生存模式死亡后会自动旁观。仍在队伍里的玩家可以等待出生，但不能在旁观期间发出请求。
	const auto &Player = GameClient()->m_aClients[Id];
	return !Player.m_Paused && !Player.m_Spec && Snap.m_pLocalInfo && Snap.m_pLocalInfo->m_Team != TEAM_SPECTATORS &&
	       (!Snap.m_SpecInfo.m_Active || Client()->IsSixup());
}

void CControls::OnNewSnapshot()
{
	const int Slot = g_Config.m_ClDummy;
	auto &SpawnWeapon = m_aSpawnWeapon[Slot];
	const int Id = GameClient()->m_Snap.m_LocalClientId;
	// 进服的首份快照可能先于 STATE_ONLINE 或本地玩家编号到达。
	if(SpawnWeapon.Done() || Client()->State() != IClient::STATE_ONLINE || Id < 0)
		return;
	if(!CanSelectSpawnWeapon())
	{
		SpawnWeapon.Cancel();
		return;
	}

	// 首份角色快照尚无前一帧可插值，m_Active 会晚一份快照才成立。只用出生时的装备判断。
	const auto &Character = GameClient()->m_Snap.m_aCharacters[Id];
	const auto *pCurrent = Character.m_Active ? &Character.m_Cur : static_cast<const CNetObj_Character *>(Client()->SnapFindItem(IClient::SNAP_CURRENT, NETOBJTYPE_CHARACTER, Id));
	SpawnWeapon.OnSnapshot(Client()->GameTick(Slot), Client()->GameTickSpeed(), g_Config.m_QmSpawnWeapon, pCurrent,
		Character.m_HasExtendedData ? &Character.m_ExtendedData : nullptr, m_aInputData[Slot]);
}

void CControls::ApplySpawnWeapon(CNetObj_PlayerInput &Output)
{
	const int Slot = g_Config.m_ClDummy;
	auto &SpawnWeapon = m_aSpawnWeapon[Slot];
	if(!SpawnWeapon.Selecting())
		return;
	if(!CanSelectSpawnWeapon())
	{
		SpawnWeapon.Cancel();
		return;
	}
	if(!GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_pLocalCharacter && (Output.m_PlayerFlags & PLAYERFLAG_PLAYING))
		SpawnWeapon.Apply(Output, g_Config.m_QmSpawnWeapon, Client()->GameTick(Slot), GameClient()->m_TClient.ShouldAppendGoresPrevWeapon());
}

// NOLINTNEXTLINE(misc-use-internal-linkage)
struct CInputState
{
	CControls *m_pControls;
	int *m_apVariables[NUM_DUMMIES];
	bool m_IsMouseAction;
};

bool CControls::AcceptQpiInput() const
{
	return GameClient()->QpiActive() && !GameClient()->m_Chat.IsActive() &&
	       (!GameClient()->m_Menus.IsActive() || GameClient()->m_Menus.IsClosing());
}

void CControls::BeginInputFrame()
{
	std::fill(std::begin(m_aMouseOnAction), std::end(m_aMouseOnAction), false);
	const int Slot = g_Config.m_ClDummy;
	if(m_aQpi[Slot].Sampling() && !AcceptQpiInput())
		CancelQpi(Slot);
}

void CControls::SetPressMotion(int Slot, vec2 Before, vec2 Delta)
{
	m_PressSlot = Slot;
	const float Factor = (g_Config.m_ClDyncam && g_Config.m_ClDyncamMousesens ? g_Config.m_ClDyncamMousesens : g_Config.m_InpMousesens) / 100.0f;
	m_PressPos = Before + Delta * Factor;
	if(Delta != vec2(0, 0))
		ClampMousePosition(m_PressPos);
}

void CControls::StoreActionAim(int Slot)
{
	if(m_PressSlot == Slot)
	{
		m_aMouseOnAction[Slot] = false;
		m_aMousePosOnAction[Slot] = m_PressPos;
	}
	else
		m_aMouseOnAction[Slot] = true;
}

void CControls::RecordQpiEdge(const int *pVariable, bool Pressed)
{
	const int Slot = g_Config.m_ClDummy;
	auto &Queue = m_aQpi[Slot];
	if(!AcceptQpiInput())
	{
		CancelQpi(Slot);
		return;
	}
	if(pVariable == &m_aInputData[Slot].m_Hook)
	{
		CNetObj_PlayerInput Aim{};
		if(Pressed && g_Config.m_ClSubTickAiming && GameClient()->m_Binds.m_HandlingNewBind)
			SetInputTarget(Aim, m_PressSlot == Slot ? m_PressPos : m_aMousePos[Slot]);
		Queue.Hook(Pressed, Aim.m_TargetX, Aim.m_TargetY);
	}
	else if(pVariable == &m_aInputData[Slot].m_Jump)
		Queue.Jump(Pressed);
	else if(pVariable == &m_aInputDirectionLeft[Slot] || pVariable == &m_aInputDirectionRight[Slot])
		Queue.Direction(Pressed, m_aInputDirectionLeft[Slot] != 0, m_aInputDirectionRight[Slot] != 0);
}

void CControls::ConKeyInputState(IConsole::IResult *pResult, void *pUserData)
{
	auto *pState = static_cast<CInputState *>(pUserData);

	if(pState->m_pControls->GameClient()->m_GameInfo.m_BugDDRaceInput && pState->m_pControls->GameClient()->m_Snap.m_SpecInfo.m_Active)
		return;

	const int Stroke = pResult->GetInteger(0);
	int *pVariable = pState->m_apVariables[g_Config.m_ClDummy];
	const int Before = *pVariable;
	*pVariable = Stroke;
	if(g_Config.m_QmQpi && Before != Stroke)
		pState->m_pControls->RecordQpiEdge(pVariable, Stroke != 0);

	if(Stroke != 0 && pState->m_IsMouseAction && g_Config.m_ClSubTickAiming && pState->m_pControls->GameClient()->m_Binds.m_HandlingNewBind)
		pState->m_pControls->StoreActionAim(g_Config.m_ClDummy);
}

void CControls::ConKeyInputCounter(IConsole::IResult *pResult, void *pUserData)
{
	auto *pState = static_cast<CInputState *>(pUserData);

	if((pState->m_pControls->GameClient()->m_GameInfo.m_BugDDRaceInput && pState->m_pControls->GameClient()->m_Snap.m_SpecInfo.m_Active) || pState->m_pControls->GameClient()->m_Spectator.IsActive())
		return;

	int *pVariable = pState->m_apVariables[g_Config.m_ClDummy];
	const int Stroke = pResult->GetInteger(0);
	// 开火、上一件和下一件武器共用计数器，滚轮切枪时 WantedWeapon 仍为零。
	if(Stroke)
		pState->m_pControls->m_aSpawnWeapon[g_Config.m_ClDummy].Cancel();
	*pVariable = QmInputCounterAfterEvent(*pVariable, Stroke);
	if(Stroke != 0 && pState->m_IsMouseAction && g_Config.m_ClSubTickAiming && pState->m_pControls->GameClient()->m_Binds.m_HandlingNewBind)
		pState->m_pControls->StoreActionAim(g_Config.m_ClDummy);
}

// NOLINTNEXTLINE(misc-use-internal-linkage)
struct CInputSet
{
	// 显式持有通用状态，不通过另一个结构的前缀视图访问。
	CInputState m_State;
	int m_Value;
};

void CControls::ConKeyInputSet(IConsole::IResult *pResult, void *pUserData)
{
	auto *pSet = static_cast<CInputSet *>(pUserData);
	if(pResult->GetInteger(0))
	{
		pSet->m_State.m_pControls->m_aSpawnWeapon[g_Config.m_ClDummy].Cancel();
		*pSet->m_State.m_apVariables[g_Config.m_ClDummy] = pSet->m_Value;
	}
}

void CControls::ConKeyInputNextPrevWeapon(IConsole::IResult *pResult, void *pUserData)
{
	auto *pSet = static_cast<CInputSet *>(pUserData);
	ConKeyInputCounter(pResult, &pSet->m_State);
	pSet->m_State.m_pControls->m_aInputData[g_Config.m_ClDummy].m_WantedWeapon = 0;
}

void CControls::OnConsoleInit()
{
	// game commands
	{
		static CInputState s_State = {this, {&m_aInputDirectionLeft[0], &m_aInputDirectionLeft[1]}, false};
		Console()->Register("+left", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "Move left");
	}
	{
		static CInputState s_State = {this, {&m_aInputDirectionRight[0], &m_aInputDirectionRight[1]}, false};
		Console()->Register("+right", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "Move right");
	}
	{
		static CInputState s_State = {this, {&m_aInputData[0].m_Jump, &m_aInputData[1].m_Jump}, false};
		Console()->Register("+jump", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "Jump");
	}
	{
		static CInputState s_State = {this, {&m_aInputData[0].m_Hook, &m_aInputData[1].m_Hook}, true};
		Console()->Register("+hook", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "Hook");
	}
	{
		static CInputState s_State = {this, {&m_aInputData[0].m_Fire, &m_aInputData[1].m_Fire}, true};
		Console()->Register("+fire", "", CFGFLAG_CLIENT, ConKeyInputCounter, &s_State, "Fire");
	}
	{
		static CInputState s_State = {this, {&m_aShowHookColl[0], &m_aShowHookColl[1]}, false};
		Console()->Register("+showhookcoll", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "Show Hook Collision");
	}
	{
		static CInputState s_State = {this, {&m_aShowWeaponTrajectory[0], &m_aShowWeaponTrajectory[1]}, false};
		Console()->Register("+showweapontrajectory", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "Show weapon trajectory guide");
	}

	{
		static CInputSet s_Set = {{this, {&m_aInputData[0].m_WantedWeapon, &m_aInputData[1].m_WantedWeapon}}, 1};
		Console()->Register("+weapon1", "", CFGFLAG_CLIENT, ConKeyInputSet, &s_Set, "Switch to hammer");
	}
	{
		static CInputSet s_Set = {{this, {&m_aInputData[0].m_WantedWeapon, &m_aInputData[1].m_WantedWeapon}}, 2};
		Console()->Register("+weapon2", "", CFGFLAG_CLIENT, ConKeyInputSet, &s_Set, "Switch to gun");
	}
	{
		static CInputSet s_Set = {{this, {&m_aInputData[0].m_WantedWeapon, &m_aInputData[1].m_WantedWeapon}}, 3};
		Console()->Register("+weapon3", "", CFGFLAG_CLIENT, ConKeyInputSet, &s_Set, "Switch to shotgun");
	}
	{
		static CInputSet s_Set = {{this, {&m_aInputData[0].m_WantedWeapon, &m_aInputData[1].m_WantedWeapon}}, 4};
		Console()->Register("+weapon4", "", CFGFLAG_CLIENT, ConKeyInputSet, &s_Set, "Switch to grenade");
	}
	{
		static CInputSet s_Set = {{this, {&m_aInputData[0].m_WantedWeapon, &m_aInputData[1].m_WantedWeapon}}, 5};
		Console()->Register("+weapon5", "", CFGFLAG_CLIENT, ConKeyInputSet, &s_Set, "Switch to laser");
	}

	{
		static CInputSet s_Set = {{this, {&m_aInputData[0].m_NextWeapon, &m_aInputData[1].m_NextWeapon}}, 0};
		Console()->Register("+nextweapon", "", CFGFLAG_CLIENT, ConKeyInputNextPrevWeapon, &s_Set, "Switch to next weapon");
	}
	{
		static CInputSet s_Set = {{this, {&m_aInputData[0].m_PrevWeapon, &m_aInputData[1].m_PrevWeapon}}, 0};
		Console()->Register("+prevweapon", "", CFGFLAG_CLIENT, ConKeyInputNextPrevWeapon, &s_Set, "Switch to previous weapon");
	}

	Console()->Register("tp_to_cursor", "", CFGFLAG_CLIENT, ConTpToCursor, this, "Practice: teleport yourself to your cursor");
	Console()->Register("tp_dummy_to_cursor", "", CFGFLAG_CLIENT, ConTpDummyToCursor, this, "Practice: teleport the other tee to your cursor");
}

void CControls::ConTpToCursor(IConsole::IResult *pResult, void *pUserData)
{
	CControls *pSelf = (CControls *)pUserData;
	if(pSelf->Client()->State() != IClient::STATE_ONLINE)
		return;

	pSelf->SendPracticeTeleportToCursor(g_Config.m_ClDummy ? IClient::CONN_DUMMY : IClient::CONN_MAIN);
}

void CControls::ConTpDummyToCursor(IConsole::IResult *pResult, void *pUserData)
{
	CControls *pSelf = (CControls *)pUserData;
	if(pSelf->Client()->State() != IClient::STATE_ONLINE)
		return;

	if(!pSelf->Client()->DummyConnected())
	{
		pSelf->GameClient()->Echo(Localize("Dummy is not connected"));
		return;
	}

	// 由被传送的一方发送：服务端只移动消息的发起者。
	pSelf->SendPracticeTeleportToCursor(g_Config.m_ClDummy ? IClient::CONN_MAIN : IClient::CONN_DUMMY);
}

vec2 CControls::CursorWorldPos() const
{
	const vec2 Center = GameClient()->m_Camera.m_Center;
	const vec2 TargetPos = m_aTargetPos[g_Config.m_ClDummy];
	return Center + (TargetPos - Center) * GameClient()->m_Camera.m_Zoom;
}

void CControls::SendPracticeTeleportToCursor(int Conn)
{
	const vec2 CursorPos = CursorWorldPos();
	CNetMsg_Cl_PracticeTeleport Msg;
	Msg.m_X = round_to_int(CursorPos.x);
	Msg.m_Y = round_to_int(CursorPos.y);
	Client()->SendPackMsg(Conn, &Msg, MSGFLAG_VITAL);
}

void CControls::OnMessage(int Msg, void *pRawMsg)
{
	if((Msg == NETMSGTYPE_SV_KILLMSG || Msg == NETMSGTYPE_SV_KILLMSGTEAM) && CanSelectSpawnWeapon())
	{
		const int Id = GameClient()->m_Snap.m_LocalClientId;
		const bool LocalDeath = Msg == NETMSGTYPE_SV_KILLMSG ?
						static_cast<const CNetMsg_Sv_KillMsg *>(pRawMsg)->m_Victim == Id :
						static_cast<const CNetMsg_Sv_KillMsgTeam *>(pRawMsg)->m_Team == GameClient()->m_Teams.Team(Id);
		if(LocalDeath)
		{
			const bool HasCharacter = Client()->SnapFindItem(IClient::SNAP_CURRENT, NETOBJTYPE_CHARACTER, Id) != nullptr;
			m_aSpawnWeapon[g_Config.m_ClDummy].OnDeath(Client()->GameTick(g_Config.m_ClDummy), Client()->GameTickSpeed(), HasCharacter);
		}
	}
	if(Msg == NETMSGTYPE_SV_WEAPONPICKUP)
	{
		CNetMsg_Sv_WeaponPickup *pMsg = (CNetMsg_Sv_WeaponPickup *)pRawMsg;
		if(g_Config.m_ClAutoswitchWeapons)
		{
			m_aSpawnWeapon[g_Config.m_ClDummy].Cancel();
			m_aInputData[g_Config.m_ClDummy].m_WantedWeapon = pMsg->m_Weapon + 1;
		}
		// We don't really know ammo count, until we'll switch to that weapon, but any non-zero count will suffice here
		m_aAmmoCount[std::max(0, pMsg->m_Weapon % NUM_WEAPONS)] = 10;
	}
}

void CControls::SetInputTarget(CNetObj_PlayerInput &Input, vec2 Pos) const
{
	if(g_Config.m_QmScaleMouseDistance && !GameClient()->m_Snap.m_SpecInfo.m_Active)
	{
		const int MaxDistance = g_Config.m_ClDyncam ? g_Config.m_ClDyncamMaxDistance : g_Config.m_ClMouseMaxDistance;
		if(MaxDistance > 5 && MaxDistance < 1000)
			Pos *= 1000.0f / (float)MaxDistance;
	}
	Input.m_TargetX = (int)Pos.x;
	Input.m_TargetY = (int)Pos.y;
	if(!Input.m_TargetX && !Input.m_TargetY)
		Input.m_TargetX = 1;
}

bool CControls::SampleDummyInput(CNetObj_PlayerInput &Output)
{
	const int Slot = g_Config.m_ClDummy;
	return m_aQpi[!Slot].CommitDummy(m_CopyQpi ? &m_aQpi[Slot] : nullptr, g_Config.m_ClDummyControl, Output);
}

int CControls::SnapInput(int *pData)
{
	const int Slot = g_Config.m_ClDummy;
	m_CopyQpi = false;
	CNetObj_PlayerInput Output;
	// update player state
	if(GameClient()->m_Chat.IsActive())
		m_aInputData[g_Config.m_ClDummy].m_PlayerFlags = PLAYERFLAG_CHATTING;
	// 收起动画期间输入已经交回游戏，IN_MENU 标志也必须立刻撤掉：
	// 否则服务器会把这几百毫秒的按键当成菜单内操作丢掉，表现就是“关掉 ESC 后操作被吞”。
	else if((GameClient()->m_Menus.IsActive() && !GameClient()->m_Menus.IsClosing()) || GameClient()->ReplaySessionStatus().ViewMode())
		m_aInputData[g_Config.m_ClDummy].m_PlayerFlags = PLAYERFLAG_IN_MENU;
	else
		m_aInputData[g_Config.m_ClDummy].m_PlayerFlags = PLAYERFLAG_PLAYING;

	if(GameClient()->m_Scoreboard.IsActive())
		m_aInputData[g_Config.m_ClDummy].m_PlayerFlags |= PLAYERFLAG_SCOREBOARD;

	if(Client()->ServerCapAnyPlayerFlag() && GameClient()->m_Controls.m_aShowHookColl[g_Config.m_ClDummy])
		m_aInputData[g_Config.m_ClDummy].m_PlayerFlags |= PLAYERFLAG_AIM;

	if(Client()->ServerCapAnyPlayerFlag() && GameClient()->m_Camera.CamType() == CCamera::CAMTYPE_SPEC)
		m_aInputData[g_Config.m_ClDummy].m_PlayerFlags |= PLAYERFLAG_SPEC_CAM;

	switch(m_aMouseInputType[g_Config.m_ClDummy])
	{
	case CControls::EMouseInputType::AUTOMATED:
		m_aInputData[g_Config.m_ClDummy].m_PlayerFlags |= PLAYERFLAG_INPUT_ABSOLUTE;
		break;
	case CControls::EMouseInputType::ABSOLUTE:
		m_aInputData[g_Config.m_ClDummy].m_PlayerFlags |= PLAYERFLAG_INPUT_ABSOLUTE | PLAYERFLAG_INPUT_MANUAL;
		break;
	case CControls::EMouseInputType::RELATIVE:
		m_aInputData[g_Config.m_ClDummy].m_PlayerFlags |= PLAYERFLAG_INPUT_MANUAL;
		break;
	}

	// TClient
	if(g_Config.m_QmSayNoPop)
		for(auto &InputData : m_aInputData)
			InputData.m_PlayerFlags &= ~PLAYERFLAG_CHATTING;

	if(g_Config.m_QmNameplatePingCircle)
		for(auto &InputData : m_aInputData)
			InputData.m_PlayerFlags |= PLAYERFLAG_SCOREBOARD;

	bool Send = m_aLastData[g_Config.m_ClDummy].m_PlayerFlags != m_aInputData[g_Config.m_ClDummy].m_PlayerFlags;

	m_aLastData[g_Config.m_ClDummy].m_PlayerFlags = m_aInputData[g_Config.m_ClDummy].m_PlayerFlags;

	// we freeze the input if chat or menu is activated
	if(!(m_aInputData[g_Config.m_ClDummy].m_PlayerFlags & PLAYERFLAG_PLAYING))
	{
		if(!GameClient()->m_GameInfo.m_BugDDRaceInput)
			ResetInput(g_Config.m_ClDummy);

		// set the target anyway though so that we can keep seeing our surroundings,
		// even if chat or menu are activated
		SetInputTarget(m_aInputData[Slot], m_aMousePos[Slot]);
		Output = m_aInputData[Slot];
		Send |= m_aQpi[Slot].Commit(Client()->PredGameTick(Slot), false, false, Output);

		// send once a second just to be sure
		Send = Send || time_get() > m_LastSendTime + time_freq();
	}
	else
	{
		vec2 Pos;
		if(g_Config.m_ClSubTickAiming && m_aMousePosOnAction[g_Config.m_ClDummy] != vec2(0.0f, 0.0f))
		{
			Pos = GameClient()->m_Controls.m_aMousePosOnAction[g_Config.m_ClDummy];
			m_aMousePosOnAction[g_Config.m_ClDummy] = vec2(0.0f, 0.0f);
		}
		else
		{
			Pos = GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy];
		}

		m_aFastInputHookAction[Slot] = false;
		m_aFastInputFireAction[Slot] = false;
		SetInputTarget(m_aInputData[Slot], Pos);
		m_aInputData[Slot].m_Direction = m_aInputDirectionRight[Slot] - m_aInputDirectionLeft[Slot];

		// 网络、复制移动和本地预测共用同一个采样器。短按不会写回实体键，松开时无需伪造按键事件。
		Output = m_aInputData[Slot];
		const bool UseHookAim = g_Config.m_ClSubTickAiming && Output.m_Fire == m_aLastData[Slot].m_Fire;
		Send |= m_aQpi[Slot].Commit(Client()->PredGameTick(Slot), GameClient()->QpiActive(), UseHookAim, Output);

		CNetObj_PlayerInput *pDummyInput = &GameClient()->m_DummyInput;

		// dummy copy moves
		if(g_Config.m_ClDummyCopyMoves)
		{
			// Don't copy any input to dummy when spectating others
			if(!GameClient()->m_Snap.m_SpecInfo.m_Active || GameClient()->m_Snap.m_SpecInfo.m_SpectatorId < 0)
			{
				// 分身键位只保存真实按键，短按在分身实际组包时覆盖，避免切换后卡键。
				m_CopyQpi = g_Config.m_QmQpi;
				pDummyInput->m_Direction = m_aInputData[Slot].m_Direction;
				pDummyInput->m_Hook = m_aInputData[Slot].m_Hook;
				pDummyInput->m_Jump = m_aInputData[Slot].m_Jump;
				pDummyInput->m_PlayerFlags = Output.m_PlayerFlags;
				pDummyInput->m_TargetX = Output.m_TargetX;
				pDummyInput->m_TargetY = Output.m_TargetY;
				pDummyInput->m_WantedWeapon = Output.m_WantedWeapon;

				if(!g_Config.m_ClDummyControl)
					pDummyInput->m_Fire += Output.m_Fire - m_aLastData[g_Config.m_ClDummy].m_Fire;

				pDummyInput->m_NextWeapon += Output.m_NextWeapon - m_aLastData[g_Config.m_ClDummy].m_NextWeapon;
				pDummyInput->m_PrevWeapon += Output.m_PrevWeapon - m_aLastData[g_Config.m_ClDummy].m_PrevWeapon;
			}

			m_aInputData[!g_Config.m_ClDummy] = *pDummyInput;
		}

		if(g_Config.m_ClDummyControl)
		{
			pDummyInput->m_Jump = g_Config.m_ClDummyJump;

			if(g_Config.m_ClDummyFire)
				pDummyInput->m_Fire = g_Config.m_ClDummyFire;
			else if((pDummyInput->m_Fire & 1) != 0)
				pDummyInput->m_Fire++;

			pDummyInput->m_Hook = g_Config.m_ClDummyHook;
			m_aInputData[!g_Config.m_ClDummy] = *pDummyInput;
		}

		// stress testing
		if(g_Config.m_DbgStress)
		{
			float t = Client()->LocalTime();
			mem_zero(&m_aInputData[g_Config.m_ClDummy], sizeof(m_aInputData[0]));

			m_aInputData[g_Config.m_ClDummy].m_Direction = ((int)t / 2) & 1;
			m_aInputData[g_Config.m_ClDummy].m_Jump = ((int)t);
			m_aInputData[g_Config.m_ClDummy].m_Fire = ((int)(t * 10));
			m_aInputData[g_Config.m_ClDummy].m_Hook = ((int)(t * 2)) & 1;
			m_aInputData[g_Config.m_ClDummy].m_WantedWeapon = ((int)t) % NUM_WEAPONS;
			m_aInputData[g_Config.m_ClDummy].m_TargetX = (int)(std::sin(t * 3) * 100.0f);
			m_aInputData[g_Config.m_ClDummy].m_TargetY = (int)(std::cos(t * 3) * 100.0f);
		}

		// check if we need to send input
		Send = Send || m_aInputData[g_Config.m_ClDummy].m_Direction != m_aLastData[g_Config.m_ClDummy].m_Direction;
		Send = Send || m_aInputData[g_Config.m_ClDummy].m_Jump != m_aLastData[g_Config.m_ClDummy].m_Jump;
		Send = Send || m_aInputData[g_Config.m_ClDummy].m_Fire != m_aLastData[g_Config.m_ClDummy].m_Fire;
		Send = Send || m_aInputData[g_Config.m_ClDummy].m_Hook != m_aLastData[g_Config.m_ClDummy].m_Hook;
		Send = Send || m_aInputData[g_Config.m_ClDummy].m_WantedWeapon != m_aLastData[g_Config.m_ClDummy].m_WantedWeapon;
		Send = Send || m_aInputData[g_Config.m_ClDummy].m_NextWeapon != m_aLastData[g_Config.m_ClDummy].m_NextWeapon;
		Send = Send || m_aInputData[g_Config.m_ClDummy].m_PrevWeapon != m_aLastData[g_Config.m_ClDummy].m_PrevWeapon;
		Send = Send || time_get() > m_LastSendTime + time_freq() / 25; // send at least 25 Hz
		Send = Send || (GameClient()->m_Snap.m_pLocalCharacter && GameClient()->m_Snap.m_pLocalCharacter->m_Weapon == WEAPON_NINJA && (m_aInputData[g_Config.m_ClDummy].m_Direction || m_aInputData[g_Config.m_ClDummy].m_Jump || m_aInputData[g_Config.m_ClDummy].m_Hook));
	}

	// 原始输入留给按键重置和分身同步。单独比较自动请求，开始和结束时都要发送变化。
	m_aLastData[Slot] = m_aInputData[Slot];
	if(g_Config.m_DbgStress)
		Output = m_aInputData[Slot];
	ApplySpawnWeapon(Output);
	const int SpawnWeapon = Output.m_WantedWeapon != m_aInputData[Slot].m_WantedWeapon ? Output.m_WantedWeapon : 0;
	Send = Send || SpawnWeapon != m_aLastSpawnWeapon[Slot];
	m_aLastSpawnWeapon[Slot] = SpawnWeapon;

	if(!Send)
		return 0;

	m_LastSendTime = time_get();
	mem_copy(pData, &Output, sizeof(Output));
	return sizeof(m_aInputData[0]);
}

void CControls::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	if(g_Config.m_ClAutoswitchWeaponsOutOfAmmo && !GameClient()->m_GameInfo.m_UnlimitedAmmo && GameClient()->m_Snap.m_pLocalCharacter)
	{
		// Keep track of ammo count, we know weapon ammo only when we switch to that weapon, this is tracked on server and protocol does not track that
		m_aAmmoCount[std::max(0, GameClient()->m_Snap.m_pLocalCharacter->m_Weapon % NUM_WEAPONS)] = GameClient()->m_Snap.m_pLocalCharacter->m_AmmoCount;
		// Autoswitch weapon if we're out of ammo
		if(m_aInputData[g_Config.m_ClDummy].m_Fire % 2 != 0 &&
			GameClient()->m_Snap.m_pLocalCharacter->m_AmmoCount == 0 &&
			GameClient()->m_Snap.m_pLocalCharacter->m_Weapon != WEAPON_HAMMER &&
			GameClient()->m_Snap.m_pLocalCharacter->m_Weapon != WEAPON_NINJA)
		{
			int Weapon;
			for(Weapon = WEAPON_LASER; Weapon > WEAPON_GUN; Weapon--)
			{
				if(Weapon == GameClient()->m_Snap.m_pLocalCharacter->m_Weapon)
					continue;
				if(m_aAmmoCount[Weapon] > 0)
					break;
			}
			if(Weapon != GameClient()->m_Snap.m_pLocalCharacter->m_Weapon)
			{
				m_aSpawnWeapon[g_Config.m_ClDummy].Cancel();
				m_aInputData[g_Config.m_ClDummy].m_WantedWeapon = Weapon + 1;
			}
		}
	}

	// update target pos
	if(GameClient()->m_Snap.m_pGameInfoObj && !GameClient()->m_Snap.m_SpecInfo.m_Active)
	{
		// make sure to compensate for smooth dyncam to ensure the cursor stays still in world space if zoomed
		vec2 DyncamOffsetDelta = GameClient()->m_Camera.m_DyncamTargetCameraOffset - GameClient()->m_Camera.m_aDyncamCurrentCameraOffset[g_Config.m_ClDummy];
		float Zoom = GameClient()->m_Camera.m_Zoom;
		m_aTargetPos[g_Config.m_ClDummy] = GameClient()->m_LocalCharacterPos + m_aMousePos[g_Config.m_ClDummy] - DyncamOffsetDelta + DyncamOffsetDelta / Zoom;
	}
	else if(GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_SpecInfo.m_UsePosition)
	{
		// 快速练习在分支世界里推进，服务器快照的旁观坐标属于另一条世界线；
		// 能解析出分支世界的目标时以它为准，否则落点会整体偏移。
		vec2 SpecPosition = GameClient()->m_Snap.m_SpecInfo.m_Position;
		GameClient()->m_FastPractice.ResolvePracticeSpectatorPosition(SpecPosition);
		m_aTargetPos[g_Config.m_ClDummy] = SpecPosition + m_aMousePos[g_Config.m_ClDummy];
	}
	else
	{
		m_aTargetPos[g_Config.m_ClDummy] = m_aMousePos[g_Config.m_ClDummy];
	}
}

bool CControls::OnCursorMove(float x, float y, IInput::ECursorType CursorType)
{
	// 合影预览的快照永远带着暂停标志（demo/同步快照都是暂停态），
	// 但那只是"世界不推进"，自由视角仍然必须能推镜头，不能跟着一起返回。
	if(!Client()->PoseSessionActive() && GameClient()->m_Snap.m_pGameInfoObj && (GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED))
		return false;

	if(CursorType == IInput::CURSOR_JOYSTICK && g_Config.m_InpControllerAbsolute && GameClient()->m_Snap.m_pGameInfoObj && !GameClient()->m_Snap.m_SpecInfo.m_Active)
	{
		vec2 AbsoluteDirection;
		if(Input()->GetActiveJoystick()->Absolute(&AbsoluteDirection.x, &AbsoluteDirection.y))
		{
			m_aMousePos[g_Config.m_ClDummy] = AbsoluteDirection * GetMaxMouseDistance();
			GameClient()->m_Controls.m_aMouseInputType[g_Config.m_ClDummy] = CControls::EMouseInputType::ABSOLUTE;
		}
		return true;
	}

	float Factor = 1.0f;
	if(g_Config.m_ClDyncam && g_Config.m_ClDyncamMousesens)
	{
		Factor = g_Config.m_ClDyncamMousesens / 100.0f;
	}
	else
	{
		switch(CursorType)
		{
		case IInput::CURSOR_MOUSE:
			Factor = g_Config.m_InpMousesens / 100.0f;
			break;
		case IInput::CURSOR_JOYSTICK:
			Factor = g_Config.m_InpControllerSens / 100.0f;
			break;
		default:
			dbg_assert_failed("CControls::OnCursorMove CursorType %d", (int)CursorType);
		}
	}

	if(Client()->PoseSessionActive())
	{
		// 合影预览：画面 1:1 跟随光标（世界位移 = 光标 / 缩放）。
		// 乘缩放是瞄准语义，取景一拉远（zoom < 1）光标走一大段画面几乎不动，
		// 看起来就是"鼠标完全没反应"。
		// 按住左键时不推镜头：此时光标归界面拖拽。预览 HUD / 地图选择弹窗打开时
		// 菜单层会先吃掉增量（OnCursorMove 返回 true），根本走不到这里。
		if(Input()->KeyIsPressed(KEY_MOUSE_1))
		{
			ClampMousePos();
			return true;
		}
		const float Sens = CursorType == IInput::CURSOR_JOYSTICK ? g_Config.m_InpControllerSens / 100.0f : g_Config.m_InpMousesens / 100.0f;
		Factor = Sens / std::max(GameClient()->m_Camera.m_Zoom, 0.05f);
	}
	else if(GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_SpecInfo.m_SpectatorId < 0)
	{
		Factor *= GameClient()->m_Camera.m_Zoom;
	}

	m_aMousePos[g_Config.m_ClDummy] += vec2(x, y) * Factor;
	GameClient()->m_Controls.m_aMouseInputType[g_Config.m_ClDummy] = CControls::EMouseInputType::RELATIVE;
	ClampMousePos();
	return true;
}

void CControls::ClampMousePos()
{
	ClampMousePosition(m_aMousePos[g_Config.m_ClDummy]);
}

void CControls::ClampMousePosition(vec2 &Position) const
{
	// 合影预览的相机中心也取自 m_aMousePos（世界坐标），必须按自由视角的方式
	// 夹到地图范围。走下面的玩家分支会把它当成「相对玩家的偏移」重新缩放，
	// 相机被拽到地图外、出图全黑。
	if((GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_SpecInfo.m_SpectatorId < 0) || Client()->PoseSessionActive())
	{
		Position.x = std::clamp(Position.x, -201.0f * 32, (Collision()->GetWidth() + 201.0f) * 32.0f);
		Position.y = std::clamp(Position.y, -201.0f * 32, (Collision()->GetHeight() + 201.0f) * 32.0f);
	}
	else
	{
		const float MouseMin = GetMinMouseDistance();
		const float MouseMax = GetMaxMouseDistance();

		float MouseDistance = length(Position);
		if(MouseDistance < 0.001f)
		{
			Position.x = 0.001f;
			Position.y = 0;
			MouseDistance = 0.001f;
		}
		if(MouseDistance < MouseMin)
			Position = normalize_pre_length(Position, MouseDistance) * MouseMin;
		MouseDistance = length(Position);
		if(MouseDistance > MouseMax)
			Position = normalize_pre_length(Position, MouseDistance) * MouseMax;

		if(g_Config.m_QmLimitMouseToScreen)
		{
			float Width, Height;
			Graphics()->CalcScreenParams(Graphics()->GameScreenAspect(), 1.0f, &Width, &Height);
			Height /= 2.0f;
			Width /= 2.0f;
			if(g_Config.m_QmLimitMouseToScreen == 2)
				Width = Height;
			Position.y = std::clamp(Position.y, -Height, Height);
			Position.x = std::clamp(Position.x, -Width, Width);
		}
	}
}

float CControls::GetMinMouseDistance() const
{
	return g_Config.m_ClDyncam ? g_Config.m_ClDyncamMinDistance : g_Config.m_ClMouseMinDistance;
}

float CControls::GetMaxMouseDistance() const
{
	float CameraMaxDistance = 200.0f;
	float FollowFactor = (g_Config.m_ClDyncam ? g_Config.m_ClDyncamFollowFactor : g_Config.m_ClMouseFollowfactor) / 100.0f;
	float DeadZone = g_Config.m_ClDyncam ? g_Config.m_ClDyncamDeadzone : g_Config.m_ClMouseDeadzone;
	float MaxDistance = g_Config.m_ClDyncam ? g_Config.m_ClDyncamMaxDistance : g_Config.m_ClMouseMaxDistance;
	return std::min((FollowFactor != 0 ? CameraMaxDistance / FollowFactor + DeadZone : MaxDistance), MaxDistance);
}

bool CControls::CheckNewInput()
{
	const bool Qpi = AcceptQpiInput();
	bool aNewInput[NUM_DUMMIES] = {};
	for(int Dummy = 0; Dummy < NUM_DUMMIES; Dummy++)
	{
		CNetObj_PlayerInput TestInput = m_aInputData[Dummy];
		if(Dummy == g_Config.m_ClDummy)
		{
			ApplySpawnWeapon(TestInput);
			TestInput.m_Direction = 0;
			if(m_aInputDirectionLeft[Dummy] && !m_aInputDirectionRight[Dummy])
				TestInput.m_Direction = -1;
			if(!m_aInputDirectionLeft[Dummy] && m_aInputDirectionRight[Dummy])
				TestInput.m_Direction = 1;
		}

		const bool Preview = Qpi && Dummy == g_Config.m_ClDummy;
		if(Preview)
		{
			const bool LockAim = g_Config.m_ClSubTickAiming && m_aMousePosOnAction[Dummy] != vec2(0.0f, 0.0f);
			SetInputTarget(TestInput, LockAim ? m_aMousePosOnAction[Dummy] : m_aMousePos[Dummy]);
			TestInput = m_aQpi[Dummy].Preview(TestInput, g_Config.m_ClSubTickAiming && TestInput.m_Fire == m_aLastData[Dummy].m_Fire);
			// 非子 tick 瞄准采用最终发包时的角度。只在首钩尚未发送且协议坐标已改变时重算。
			if(!g_Config.m_ClSubTickAiming && TestInput.m_Hook && !m_aQpi[Dummy].HookHeld(m_aLastData[Dummy].m_Hook != 0) &&
				(TestInput.m_TargetX != m_aFastInput[Dummy].m_TargetX || TestInput.m_TargetY != m_aFastInput[Dummy].m_TargetY))
				aNewInput[Dummy] = true;
		}

		if(m_aFastInput[Dummy].m_Direction != TestInput.m_Direction)
			aNewInput[Dummy] = true;
		if(m_aFastInput[Dummy].m_Hook != TestInput.m_Hook)
			aNewInput[Dummy] = true;
		if(m_aFastInput[Dummy].m_Fire != TestInput.m_Fire)
			aNewInput[Dummy] = true;
		if(m_aFastInput[Dummy].m_Jump != TestInput.m_Jump)
			aNewInput[Dummy] = true;
		if(m_aFastInput[Dummy].m_NextWeapon != TestInput.m_NextWeapon)
			aNewInput[Dummy] = true;
		if(m_aFastInput[Dummy].m_PrevWeapon != TestInput.m_PrevWeapon)
			aNewInput[Dummy] = true;
		if(m_aFastInput[Dummy].m_WantedWeapon != TestInput.m_WantedWeapon)
			aNewInput[Dummy] = true;

		if(Preview)
		{
			m_aFastInput[Dummy] = TestInput;
			continue;
		}

		bool SetMousePos = false;
		// Keep fast input target stable until hook/fire actions are consumed.
		if(Dummy == g_Config.m_ClDummy)
		{
			if(m_aFastInput[Dummy].m_Hook == 0 && TestInput.m_Hook == 1)
			{
				m_aFastInputHookAction[Dummy] = true;
				SetMousePos = true;
			}
			if(m_aFastInput[Dummy].m_Fire != TestInput.m_Fire && TestInput.m_Fire % 2 == 1)
			{
				m_aFastInputFireAction[Dummy] = true;
				SetMousePos = true;
			}
			if(!m_aFastInputHookAction[Dummy] && !m_aFastInputFireAction[Dummy])
				SetMousePos = true;
		}

		if(SetMousePos)
		{
			TestInput.m_TargetX = (int)m_aMousePos[Dummy].x;
			TestInput.m_TargetY = (int)m_aMousePos[Dummy].y;
		}
		else
		{
			TestInput.m_TargetX = m_aFastInput[Dummy].m_TargetX;
			TestInput.m_TargetY = m_aFastInput[Dummy].m_TargetY;
		}

		m_aFastInput[Dummy] = TestInput;
	}

	return aNewInput[0] || aNewInput[1];
}
