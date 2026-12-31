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
#include <game/client/components/console.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/demo_display.h>
#include <game/client/components/qmclient/input_state.h>
#include <game/client/components/qmclient/practice_cursor.h>
#include <game/client/components/qmclient/spectator_cursor.h>
#include <game/client/components/scoreboard.h>
#include <game/client/gameclient.h>
#include <game/collision.h>
#include <game/localization.h>

#include <algorithm>
#include <limits>

CControls::CControls()
{
	mem_zero(&m_aLastData, sizeof(m_aLastData));
	std::fill(std::begin(m_aMousePos), std::end(m_aMousePos), vec2(0.0f, 0.0f));
	std::fill(std::begin(m_aTargetPos), std::end(m_aTargetPos), vec2(0.0f, 0.0f));
	std::fill(std::begin(m_aMouseInputType), std::end(m_aMouseInputType), EMouseInputType::ABSOLUTE);
	std::fill(std::begin(m_aShowWeaponTrajectory), std::end(m_aShowWeaponTrajectory), 0);
}

void CControls::OnReset()
{
	m_CursorFrame.Cancel();
	m_PressSlot = -1;
	m_InputOwner.Reset(g_Config.m_ClDummy);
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
	{
		m_aBoundHook[Dummy] = false;
		m_aQpi[Dummy] = {};
		m_InputOwner.Rebase(Dummy, {});
	}
	else if(Dummy != g_Config.m_ClDummy)
		ReleaseDummyButtons(Dummy);
	m_aFastInputHookAction[Dummy] = false;
	m_aFastInputFireAction[Dummy] = false;
	ResetHeldInput(m_aLastData[Dummy], m_aInputData[Dummy], HookReset, RebaseCounters);

	m_aInputDirectionLeft[Dummy] = 0;
	m_aInputDirectionRight[Dummy] = 0;
}

void CControls::ReleaseDummyButtons(int Slot)
{
	m_InputOwner.ReleaseButtons(Slot, m_aInputData[Slot], m_aLastData[Slot]);
}

void CControls::CancelQpi(int Slot)
{
	m_InputOwner.CancelMotion(Slot);
	m_DummyActions.Cancel();
	m_DummyLink = {};
	m_QpiDummySlot = -1;
	m_aActionAim[Slot].Reset();
	if(!m_aQpi[Slot].Sampling())
		return;
	m_aQpi[Slot].Cancel();
}

void CControls::OnRelease()
{
	m_CursorFrame.Cancel();
	m_PressSlot = -1;
	ReleaseDummyButtons(!m_InputOwner.Slot());
	for(int Slot = 0; Slot < NUM_DUMMIES; ++Slot)
		CancelQpi(Slot);
}

void CControls::OnPlayerDeath()
{
	CancelQpi(g_Config.m_ClDummy);
	std::fill(std::begin(m_aAmmoCount), std::end(m_aAmmoCount), 0);
}

void CControls::PrepareInputOwner()
{
	if(m_InputOwner.Slot() != g_Config.m_ClDummy && Client()->DummyConnected())
		OnDummySwap();
	// 必须先结清自动锤，再接收这次独立开火。即使只补发分身也走同一条路径。
	if(!g_Config.m_ClDummyHammer)
		m_InputOwner.LeaveHammer(m_aInputData, m_aLastData);
}

void CControls::OnDummySwap()
{
	const int Slot = g_Config.m_ClDummy;
	m_InputOwner.Handoff(Slot, g_Config.m_ClDummyResetOnSwitch, m_aInputData, m_aLastData, [&](int ResetSlot) {
		m_aBoundHook[!Slot] = false;
		CancelQpi(!Slot);
		for(auto &SpawnWeapon : m_aSpawnWeapon)
			SpawnWeapon.Cancel();
		if(ResetSlot >= 0)
		{
			ResetInput(ResetSlot);
			m_aInputData[ResetSlot].m_Hook = 0;
		}
	});
	GameClient()->m_FastPractice.PreviewActions(Slot, m_aLastData[Slot]);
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
		SpawnWeapon.Apply(Output, g_Config.m_QmSpawnWeapon, Client()->GameTick(Slot), GameClient()->m_QmGores.ShouldAppendGoresPrevWeapon());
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
	return GameClient()->QpiActive() && CanPreviewInput();
}

bool CControls::CanPreviewInput() const
{
	return !GameClient()->m_Chat.IsActive() &&
	       (!GameClient()->m_GameConsole.IsActive() || GameClient()->m_GameConsole.IsClosing()) &&
	       (!GameClient()->m_Menus.IsActive() || GameClient()->m_Menus.IsClosing());
}

void CControls::BeginInputFrame(int MouseSlot, vec2 Before, EMouseInputType Type, vec2 Total)
{
	if(MouseSlot >= 0)
	{
		m_CursorFrame.Begin(MouseSlot, Before, Total, CursorSensitivity(IInput::CURSOR_MOUSE));
		m_SegmentType = Type;
	}
	else
		m_CursorFrame.Cancel();
	PrepareInputOwner();
	const int Slot = g_Config.m_ClDummy;
	if((m_aQpi[Slot].Sampling() || m_DummyActions.Pending()) && !AcceptQpiInput())
		CancelQpi(Slot);
}

void CControls::FinishInputFrame()
{
	m_CursorFrame.Cancel();
	m_PressSlot = -1;
	PrepareInputOwner();
	const bool LostFocus = Input()->FocusLostThisUpdate();
	if(LostFocus)
		GameClient()->m_Binds.OnFocusLost();
	// 消费事件期间也可能打开浮层或丢失焦点。取消旧短按和瞄准点，但保留
	// 实际按住的键以及已经发出的短按下一拍必须补发的松开。
	if(g_Config.m_QmQpi && (LostFocus || !CanPreviewInput()))
		CancelQpi(g_Config.m_ClDummy);
	if(g_Config.m_ClSubTickAiming)
		for(int Slot = 0; Slot < NUM_DUMMIES; ++Slot)
			m_aActionAim[Slot].Finish(m_aMousePos[Slot]);
}

void CControls::BeginInputEvent(int Slot, const IInput::CEvent &Event)
{
	if(!Event.m_HasMouseSample || !m_CursorFrame.Owns(Slot))
		return;
	m_PressSlot = Slot;
	m_PressPos = m_CursorFrame.Position(Event.m_MouseAtEvent, [this](vec2 &Pos) { ClampMousePosition(Pos); });
}

void CControls::EndInputEvent(int Slot, const IInput::CEvent &Event)
{
	const int Next = g_Config.m_ClDummy;
	if(Slot != Next)
	{
		// 切换之前整帧已施加给旧角色。把它还原到切换时刻，剩余位移留给新角色。
		if(m_PressSlot == Slot && m_CursorFrame.Owns(Slot) && Client()->DummyConnected() && AcceptQpiInput() && !Client()->PoseSessionActive())
		{
			m_aMousePos[Slot] = m_PressPos;
			m_aMouseInputType[Slot] = m_CursorFrame.Moved(Event.m_MouseAtEvent) ? EMouseInputType::RELATIVE : m_SegmentType;
			m_SegmentType = m_aMouseInputType[Next];
			m_aMousePos[Next] = m_CursorFrame.Transfer(Next, m_aMousePos[Next], Event.m_MouseAtEvent, [this](vec2 &Pos) { ClampMousePosition(Pos); });
			if(m_CursorFrame.Remaining())
				m_aMouseInputType[Next] = EMouseInputType::RELATIVE;
		}
		else
			m_CursorFrame.Cancel();
	}
	m_PressSlot = -1;
}

void CControls::StoreActionAim(int Slot, CActionAim::EAction Action)
{
	// 同一条绑定可以先切分身再出手。此时新主控的起点就是切换时的准星。
	m_aActionAim[Slot].Press(Action, m_PressSlot == Slot ? m_PressPos : m_aMousePos[Slot], m_PressSlot < 0);
}

// 预览和实际组包共用一次选择。只有组包成功走到输入采样时才消费按下的位置。
bool CControls::SampleAim(int Slot, bool Precision, CNetObj_PlayerInput &Input) const
{
	const bool SubTick = g_Config.m_ClSubTickAiming != 0;
	const int LastFire = m_aLastData[Slot].m_Fire;
	const vec2 Mouse = m_aMousePos[Slot];
	SetInputTarget(Input, SubTick ? m_aActionAim[Slot].Sample(Mouse, Precision, LastFire, Input.m_Fire) : Mouse);
	return CQpiInput::CanUseHookAim(SubTick, LastFire, Input.m_Fire);
}

void CControls::RecordInputEdge(const int *pVariable, bool Pressed)
{
	const int Slot = g_Config.m_ClDummy;
	// 已执行的按下需要在菜单、解绑或失焦时配对松开。普通操作和练习也走同一条登记路径。
	using EButton = CGameplayBindRelease::EButton;
	const bool Hook = pVariable == &m_aInputData[Slot].m_Hook;
	const bool Jump = pVariable == &m_aInputData[Slot].m_Jump;
	const bool Left = pVariable == &m_aInputDirectionLeft[Slot];
	if(!Hook && !Jump && !Left && pVariable != &m_aInputDirectionRight[Slot])
		return;
	auto *pPress = GameClient()->m_Binds.Pressing();
	if(pPress)
	{
		const auto Move = Left ? EButton::LEFT : EButton::RIGHT;
		pPress->Button(Slot, Hook ? EButton::HOOK : Jump ? EButton::JUMP :
								   Move,
			Pressed);
		if(Hook)
			m_aBoundHook[Slot] |= Pressed;
	}

	if(!g_Config.m_QmQpi)
		return;
	if(!AcceptQpiInput())
	{
		CancelQpi(Slot);
		return;
	}
	auto &Queue = m_aQpi[Slot];
	if(Hook)
	{
		CNetObj_PlayerInput Aim{};
		if(Pressed && g_Config.m_ClSubTickAiming && pPress)
			SetInputTarget(Aim, m_PressSlot == Slot ? m_PressPos : m_aMousePos[Slot]);
		Queue.Hook(Pressed, Aim.m_TargetX, Aim.m_TargetY);
	}
	else if(Jump)
		Queue.Jump(Pressed);
	else
	{
		const bool OtherHeld = (Left ? m_aInputDirectionRight[Slot] : m_aInputDirectionLeft[Slot]) != 0;
		Queue.Direction(Left ? CQpiInput::EMoveKey::LEFT : CQpiInput::EMoveKey::RIGHT, Pressed, OtherHeld);
	}
}

void CControls::ConKeyInputState(IConsole::IResult *pResult, void *pUserData)
{
	auto *pState = static_cast<CInputState *>(pUserData);

	if(pState->m_pControls->GameClient()->m_GameInfo.m_BugDDRaceInput && pState->m_pControls->GameClient()->m_Snap.m_SpecInfo.m_Active)
		return;

	const int Stroke = pResult->GetInteger(0);
	pState->m_pControls->PrepareInputOwner();
	int *pVariable = pState->m_apVariables[g_Config.m_ClDummy];
	const int Before = *pVariable;
	*pVariable = Stroke;
	if(Before != Stroke)
		pState->m_pControls->RecordInputEdge(pVariable, Stroke != 0);

	if(Stroke != 0 && pState->m_IsMouseAction && g_Config.m_ClSubTickAiming && pState->m_pControls->GameClient()->m_Binds.Pressing())
		pState->m_pControls->StoreActionAim(g_Config.m_ClDummy, CActionAim::EAction::HOOK);
}

void CControls::ConKeyInputCounter(IConsole::IResult *pResult, void *pUserData)
{
	auto *pState = static_cast<CInputState *>(pUserData);

	if((pState->m_pControls->GameClient()->m_GameInfo.m_BugDDRaceInput && pState->m_pControls->GameClient()->m_Snap.m_SpecInfo.m_Active) || pState->m_pControls->GameClient()->m_Spectator.IsActive())
		return;

	pState->m_pControls->PrepareInputOwner();
	int *pVariable = pState->m_apVariables[g_Config.m_ClDummy];
	const int Stroke = pResult->GetInteger(0);
	// 开火、上一件和下一件武器共用计数器，滚轮切枪时 WantedWeapon 仍为零。
	if(Stroke)
		pState->m_pControls->m_aSpawnWeapon[g_Config.m_ClDummy].Cancel();
	if((*pVariable & 1) != Stroke)
	{
		auto *pControls = pState->m_pControls;
		if(auto *pPress = pControls->GameClient()->m_Binds.Pressing())
		{
			using EButton = CGameplayBindRelease::EButton;
			const int Slot = g_Config.m_ClDummy;
			const bool Next = pVariable == &pControls->m_aInputData[Slot].m_NextWeapon;
			const auto Weapon = Next ? EButton::NEXT : EButton::PREV;
			pPress->Button(Slot, pState->m_IsMouseAction ? EButton::FIRE : Weapon, Stroke != 0);
		}
	}
	*pVariable = QmInputCounterAfterEvent(*pVariable, Stroke);
	if(Stroke != 0 && pState->m_IsMouseAction && g_Config.m_ClSubTickAiming && pState->m_pControls->GameClient()->m_Binds.Pressing() &&
		!pState->m_pControls->GameClient()->m_FastPractice.SuppressingActions(g_Config.m_ClDummy))
		pState->m_pControls->StoreActionAim(g_Config.m_ClDummy, CActionAim::EAction::FIRE);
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
		pSet->m_State.m_pControls->PrepareInputOwner();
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

std::optional<vec2> CControls::SpectatorCursorTarget() const
{
	const auto &Snap = GameClient()->m_Snap;
	const auto &Spec = Snap.m_SpecInfo;
	const auto &Cursor = GameClient()->m_CursorInfo;
	const SQmSpectatorCursorView View{Client()->State() == IClient::STATE_DEMOPLAYBACK, Snap.m_pLocalCharacter != nullptr,
		Spec.m_Active && Spec.m_SpectatorId != SPEC_FREEVIEW, g_Config.m_ClSpecCursor != 0};
	return View.Select(Cursor.IsAvailable() ? std::optional{Cursor.WorldTarget()} : std::nullopt);
}

vec2 CControls::DisplayCursorWorldPos() const
{
	const auto &Snap = GameClient()->m_Snap;
	const auto &Spec = Snap.m_SpecInfo;
	const bool Playback = Client()->State() == IClient::STATE_DEMOPLAYBACK;
	if(!Playback && Snap.m_pLocalCharacter)
		return CursorWorldPos();

	// 只在远端准星实际显示时跟随它。屏幕边缘裁剪由 HUD 处理，世界坐标无需二次投影。
	if(const auto Target = SpectatorCursorTarget(); Target && Snap.m_pGameInfoObj && !Client()->PoseCaptureActive() &&
							!GameClient()->m_HudEditor.IsActive() && g_Config.m_QmCursorScale > 0)
	{
#if defined(CONF_VIDEORECORDER)
		const bool RenderOnly = IVideo::Current() && (Playback || GameClient()->ReplaySessionStatus().ViewMode()) &&
					qm_demo_display::Resolve(g_Config, true, true).m_RenderDemoOnly;
		if(!RenderOnly)
#endif
			return *Target;
	}

	// 无远端准星时沿用本地鼠标。跟随模式以观察对象为基准，自由视角取平滑后的镜头中心。
	if(!Spec.m_Active)
		return CursorWorldPos();
	const auto &Camera = GameClient()->m_Camera;
	if(!Spec.m_UsePosition)
		return Camera.m_Center;
	vec2 SpecPosition = Spec.m_Position;
	GameClient()->m_FastPractice.ResolvePracticeSpectatorPosition(SpecPosition);
	return QmPracticeCursorWorldPosition(m_aTargetPos[g_Config.m_ClDummy], Camera.m_Center, SpecPosition,
		Camera.m_Zoom, EQmPracticeCursorSpace::FOLLOW);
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

SDummyInputRoute CControls::DummyRoute(bool AllowCopy)
{
	return {AllowCopy && g_Config.m_ClDummyCopyMoves, g_Config.m_ClDummyControl != 0, g_Config.m_ClDummyJump, g_Config.m_ClDummyFire, g_Config.m_ClDummyHook};
}

void CControls::RecordDummyActions(int Slot, const SDummyInputRoute &Before)
{
	if(Slot != g_Config.m_ClDummy || !Client()->DummyConnected() || GameClient()->m_aLocalIds[!Slot] < 0 || g_Config.m_ClDummyHammer || !AcceptQpiInput())
	{
		m_DummyActions.Cancel();
		return;
	}
	auto After = DummyRoute(true);
	if(!Before.m_Control && !After.m_Control && !m_DummyActions.Pending())
		return;
	CNetObj_PlayerInput Aim{};
	if(After.m_Copy && g_Config.m_ClSubTickAiming)
		SetInputTarget(Aim, m_PressSlot == Slot ? m_PressPos : m_aMousePos[Slot]);
	auto Previous = Before;
	if(GameClient()->m_FastPractice.SuppressingActions(!Slot))
		Previous.m_Fire = After.m_Fire = 0;
	m_DummyActions.Record(Previous, After, Aim.m_TargetX, Aim.m_TargetY);
}

void CControls::ResetDummyInput()
{
	PrepareInputOwner();
	const int Other = !m_InputOwner.Slot();
	ReleaseDummyButtons(Other);
	const auto Counters = SQmInputCounters::From(m_aInputData[Other]).Released();
	ResetInput(Other, EHookReset::RELEASE_HELD);
	Counters.Store(m_aInputData[Other]);
	Counters.Store(m_aLastData[Other]);
	m_InputOwner.Buttons(Other).RequestSend();
}

void CControls::OnDummyDisconnect()
{
	// 通知到达时配置已指回主号。先结清主号在分身视角下的操作，再丢弃已断开的槽。
	OnDummySwap();
	constexpr int Slot = IClient::CONN_DUMMY;
	m_aLastData[Slot] = {};
	ResetInput(Slot, EHookReset::RELEASE_HELD, true);
	m_aFastInput[Slot] = {};
	m_aSpawnWeapon[Slot] = {};
	m_aLastSpawnWeapon[Slot] = 0;
}

void CControls::RebaseActions(int Slot, const SQmInputCounters &Counters, bool ResetMovement)
{
	CancelQpi(Slot);
	m_aQpi[Slot] = {};
	if(ResetMovement)
		m_aBoundHook[Slot] = false;
	m_aFastInputHookAction[Slot] = false;
	m_aFastInputFireAction[Slot] = false;
	for(auto *pInput : {&m_aInputData[Slot], &m_aLastData[Slot], &m_aFastInput[Slot]})
	{
		Counters.Store(*pInput);
		pInput->m_WantedWeapon = 0;
		if(ResetMovement)
		{
			pInput->m_Direction = 0;
			pInput->m_Jump = 0;
			pInput->m_Hook = 0;
		}
	}
	if(ResetMovement)
	{
		m_aInputDirectionLeft[Slot] = 0;
		m_aInputDirectionRight[Slot] = 0;
	}
	m_InputOwner.Rebase(Slot, m_aInputData[Slot]);
}

int CControls::SnapSpectatorInput(int *pData, int Slot, bool Force)
{
	const bool Local = Slot == g_Config.m_ClDummy;
	if(!Local)
		m_InputOwner.LeaveHammer(m_aInputData, m_aLastData);
	const auto &Previous = m_InputOwner.Sampled(Slot);
	auto &Physical = m_aInputData[Slot];
	if(Local)
		SetInputTarget(Physical, m_aMousePos[Slot]);
	qm_mobile_spectator::NeutralizeGameplayInput(Physical, Previous);
	const bool Changed = QmInputActionsChanged(Physical, Previous) || Physical.m_PlayerFlags != Previous.m_PlayerFlags;
	const int64_t Now = time_get();
	const auto Interval = (Physical.m_PlayerFlags & PLAYERFLAG_PLAYING) ? time_freq() / 25 : time_freq();
	const bool Send = Force || Changed || (Local && Now > m_LastSendTime + Interval);
	// 关闭观战模式后第一拍仍从已发送的按键状态开始，不能补发观战时滚过的武器。
	RebaseActions(Slot, SQmInputCounters::From(Physical), true);
	m_aLastData[Slot] = m_aFastInput[Slot] = Physical;
	if(!Send)
		return 0;
	if(Local)
		m_LastSendTime = Now;
	mem_copy(pData, &Physical, sizeof(Physical));
	return sizeof(Physical);
}

int CControls::SnapDummyInput(int *pData, bool Force)
{
	const int Slot = m_InputOwner.Slot();
	const int Other = !Slot;
	if(GameClient()->SpectatorInputOnly())
		return SnapSpectatorInput(pData, Other, Force);
	auto &Physical = m_aInputData[Other];
	CQpiDummyActions::SSample Copy{};
	int PrecisionTick = 0;
	if(!g_Config.m_ClDummyHammer && GameClient()->QpiActive())
	{
		const int Tick = Client()->PredGameTick(Slot);
		const bool CanPreview = CanPreviewInput();
		if(CanPreview)
			PrecisionTick = Tick;
		if(m_DummyActions.Prepared(Tick, Slot) || CanPreview)
		{
			const auto &Spec = GameClient()->m_Snap.m_SpecInfo;
			const auto Route = DummyRoute(!Spec.m_Active || Spec.m_SpectatorId < 0);
			Copy = m_DummyActions.Sample(Tick, Slot, Route, m_InputOwner.Sampled(Slot), m_aLastData[Slot], Physical, m_InputOwner.Buttons(Other));
		}
		else
			m_DummyActions.Cancel();
		m_DummyLink = Copy.m_Link;
	}
	const auto Actions = GameClient()->m_FastPractice.BeginActionSample(Other, Physical, g_Config.m_ClDummyHammer);
	if(g_Config.m_ClDummyHammer && !Actions.m_Blocked)
	{
		const auto *pHammer = m_InputOwner.SampleHammer(Physical, g_Config.m_ClDummyRestoreWeapon, [&] { return GameClient()->DummyHammerDirection(); });
		if(!pHammer)
			return 0;
		mem_copy(pData, pHammer, sizeof(*pHammer));
		return sizeof(*pHammer);
	}
	auto Output = Physical;
	const auto *pMain = Copy.m_Link.m_Copy ? &Copy.m_Source : nullptr;
	const bool Restore = m_aQpi[Other].CommitDummy(pMain, m_DummyLink.m_OwnButtons, Output);
	const bool Send = m_InputOwner.CommitDummy(Output, Force || Restore || Actions.m_Send, PrecisionTick);
	// 短按只写入发包副本，切人和菜单重置沿用实体键。
	if(Send)
		m_aLastData[Other] = Physical;
	Actions.RestoreHeld(Physical);
	if(!Send)
		return 0;
	mem_copy(pData, &Output, sizeof(Output));
	return sizeof(Output);
}

bool CControls::NeedsPeriodicInput(const CNetObj_PlayerInput &Input) const
{
	// 至少每秒发送 25 次。忍者使用方向、跳跃或钩子时每拍都采样。
	return time_get() > m_LastSendTime + time_freq() / 25 ||
	       (GameClient()->m_Snap.m_pLocalCharacter && GameClient()->m_Snap.m_pLocalCharacter->m_Weapon == WEAPON_NINJA &&
		       (Input.m_Direction || Input.m_Jump || Input.m_Hook));
}

int CControls::SnapInput(int *pData, bool Force)
{
	const int Slot = g_Config.m_ClDummy;
	m_DummyLink = {};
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

	if(GameClient()->SpectatorInputOnly())
		return SnapSpectatorInput(pData, Slot, Force);

	// 在处理瞄准、短按和复制前结清动作，保证输入环、网络与预测使用同一组计数。
	const auto Actions = GameClient()->m_FastPractice.BeginActionSample(Slot, m_aInputData[Slot], false);
	if(Actions.m_Blocked)
		SQmInputCounters::From(m_aInputData[Slot]).Store(m_aLastData[Slot]);
	// 即使角色没有操作变化，缺基准时也要把重新同步请求带给服务器。
	bool Send = Force || Actions.m_Send || m_aLastData[g_Config.m_ClDummy].m_PlayerFlags != m_aInputData[g_Config.m_ClDummy].m_PlayerFlags;

	Send |= m_InputOwner.Buttons(Slot).TakeSend();
	int PrecisionTick = 0;

	m_aLastData[g_Config.m_ClDummy].m_PlayerFlags = m_aInputData[g_Config.m_ClDummy].m_PlayerFlags;

	// we freeze the input if chat or menu is activated
	if(!(m_aInputData[g_Config.m_ClDummy].m_PlayerFlags & PLAYERFLAG_PLAYING))
	{
		m_DummyActions.Cancel();
		ReleaseDummyButtons(!Slot);
		// 临时重置仍保留已经挂住的钩子，但不能用上一包覆盖菜单期间收到的松开。
		const bool KeepPhysical = m_aBoundHook[Slot];
		Send |= KeepPhysical && m_aLastData[Slot].m_Hook && !m_aInputData[Slot].m_Hook;
		if(!GameClient()->m_GameInfo.m_BugDDRaceInput)
			ResetInput(Slot, KeepPhysical ? EHookReset::KEEP_IF_STILL_HELD : EHookReset::KEEP_HELD);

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
		m_aFastInputHookAction[Slot] = false;
		m_aFastInputFireAction[Slot] = false;
		const bool Precision = GameClient()->QpiActive();
		const bool UseHookAim = SampleAim(Slot, Precision, m_aInputData[Slot]);
		m_aActionAim[Slot].Reset();
		m_aInputData[Slot].m_Direction = m_aInputDirectionRight[Slot] - m_aInputDirectionLeft[Slot];

		// 网络、复制移动和本地预测共用同一个采样器。短按不会写回实体键，松开时无需伪造按键事件。
		Output = m_aInputData[Slot];
		const int Tick = Client()->PredGameTick(Slot);
		Send |= m_aQpi[Slot].Commit(Tick, Precision, UseHookAim, Output);
		if(Precision && CanPreviewInput())
		{
			PrecisionTick = Tick;
			Send = Send || m_InputOwner.NeedMotionSample(Slot, Tick, Output) ||
			       GameClient()->m_QpiFrame.NeedsHookAim(Tick, GameClient()->m_Snap.m_LocalClientId, m_InputOwner.Sampled(Slot), Output);
		}

		const auto &Spec = GameClient()->m_Snap.m_SpecInfo;
		const auto Route = DummyRoute(!Spec.m_Active || Spec.m_SpectatorId < 0);
		const bool WithDummy = Client()->DummyConnected() && !g_Config.m_ClDummyHammer &&
				       (!Precision || GameClient()->m_aLocalIds[!Slot] >= 0);
		if(Precision && WithDummy)
			m_DummyActions.Prepare(Tick, Route, {Slot, m_aInputData[Slot], Output, m_aLastData[Slot]});
		else
		{
			m_DummyActions.Cancel();
			if(WithDummy)
			{
				auto &Buttons = m_InputOwner.Buttons(!Slot);
				m_DummyLink = Route.Link(Buttons);
				if(Route.Active() || Buttons.Held())
					(void)Route.Apply(m_aInputData[!Slot], m_aInputData[Slot], Output, m_aLastData[Slot], &Buttons);
			}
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
		Send = Send || QmInputActionsChanged(m_aInputData[Slot], m_aLastData[Slot]);
		Send = Send || NeedsPeriodicInput(m_aInputData[Slot]);
	}

	// 原始输入留给按键重置和分身同步。单独比较自动请求，开始和结束时都要发送变化。
	if(!m_aInputData[Slot].m_Hook)
		m_aBoundHook[Slot] = false;
	m_aLastData[Slot] = m_aInputData[Slot];
	if(g_Config.m_DbgStress)
		Output = m_aInputData[Slot];
	if(!Actions.m_Blocked)
		ApplySpawnWeapon(Output);
	const int SpawnWeapon = Output.m_WantedWeapon != m_aInputData[Slot].m_WantedWeapon ? Output.m_WantedWeapon : 0;
	Send = Send || SpawnWeapon != m_aLastSpawnWeapon[Slot];
	m_aLastSpawnWeapon[Slot] = SpawnWeapon;
	if(m_aInputData[Slot].m_PlayerFlags & PLAYERFLAG_PLAYING)
		Actions.RestoreHeld(m_aInputData[Slot]);

	if(!PrecisionTick)
		m_InputOwner.CancelMotion(Slot);
	if(!Send)
		return 0;

	m_LastSendTime = time_get();
	m_InputOwner.Record(Slot, Output, PrecisionTick);
	mem_copy(pData, &Output, sizeof(Output));
	return sizeof(m_aInputData[0]);
}

void CControls::UpdateFrame()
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
	const bool LocalPracticeSpec = GameClient()->m_FastPractice.IsLocalPracticeSpectating();
	if(GameClient()->m_Snap.m_pGameInfoObj && !GameClient()->m_Snap.m_SpecInfo.m_Active && !LocalPracticeSpec)
	{
		m_aTargetPos[g_Config.m_ClDummy] = GameClient()->m_Camera.LocalView().Cursor(m_aMousePos[g_Config.m_ClDummy]);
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

float CControls::CursorSensitivity(IInput::ECursorType Type)
{
	if(g_Config.m_ClDyncam && g_Config.m_ClDyncamMousesens)
		return g_Config.m_ClDyncamMousesens / 100.0f;
	dbg_assert(Type == IInput::CURSOR_MOUSE || Type == IInput::CURSOR_JOYSTICK, "Unexpected cursor type %d", (int)Type);
	return (Type == IInput::CURSOR_JOYSTICK ? g_Config.m_InpControllerSens : g_Config.m_InpMousesens) / 100.0f;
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

	float Factor = CursorSensitivity(CursorType);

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

bool CControls::UpdateFastInput(int Slot, bool Local)
{
	auto Input = m_aInputData[Slot];
	auto &Previous = m_aFastInput[Slot];
	GameClient()->m_FastPractice.PreviewActions(Slot, Input);
	bool SetMousePos = false;
	if(Local)
	{
		if(!GameClient()->m_FastPractice.SuppressingActions(Slot))
			ApplySpawnWeapon(Input);
		Input.m_Direction = (m_aInputDirectionRight[Slot] != 0) - (m_aInputDirectionLeft[Slot] != 0);
		if(!Previous.m_Hook && Input.m_Hook == 1)
		{
			m_aFastInputHookAction[Slot] = true;
			SetMousePos = true;
		}
		if(Previous.m_Fire != Input.m_Fire && Input.m_Fire % 2 == 1)
		{
			m_aFastInputFireAction[Slot] = true;
			SetMousePos = true;
		}
		if(!m_aFastInputHookAction[Slot] && !m_aFastInputFireAction[Slot])
			SetMousePos = true;
	}
	Input.m_TargetX = SetMousePos ? (int)m_aMousePos[Slot].x : Previous.m_TargetX;
	Input.m_TargetY = SetMousePos ? (int)m_aMousePos[Slot].y : Previous.m_TargetY;
	const bool Changed = QmInputActionsChanged(Input, Previous);
	Previous = Input;
	return Changed;
}

bool CControls::CheckNewInput(bool Precision)
{
	PrepareInputOwner();
	const int Slot = g_Config.m_ClDummy;
	const int Other = Slot ^ 1;
	const int OldDummy = m_QpiDummySlot;
	m_QpiDummySlot = -1;
	if(!Precision || !CanPreviewInput())
	{
		// 切换主控和快速练习时实际使用的槽位由角色决定，两份输入都要保留。
		const bool MainChanged = UpdateFastInput(Slot, true);
		const bool OtherChanged = UpdateFastInput(Other, false);
		return MainChanged || OtherChanged || OldDummy >= 0;
	}

	auto Input = m_aInputData[Slot];
	Input.m_Direction = m_aInputDirectionRight[Slot] - m_aInputDirectionLeft[Slot];
	GameClient()->m_FastPractice.PreviewActions(Slot, Input);
	const bool UseHookAim = SampleAim(Slot, true, Input);
	Input = m_aQpi[Slot].Preview(Input, UseHookAim);

	// 只检查这一拍已发布的实际预览。主控和分身共用主控时间，不用分身上次切换前的旧时钟。
	const auto HeldAim = [&](int Id, const CNetObj_PlayerInput &Sample) {
		return GameClient()->m_QpiFrame.UsedHeldAim(Client()->PredGameTick(Slot), GameClient()->m_Snap.m_LocalClientId, Id, Sample);
	};
	bool Changed = false;
	// 单人操作和上锤模式都没有需要采样的分身键。分身和主控使用同一次鼠标取样，
	// 独立控制的钩、跳、开火则使用分身自己的实时按键。
	const auto &Buttons = m_InputOwner.Buttons(Other);
	if((g_Config.m_ClDummyCopyMoves || g_Config.m_ClDummyControl || Buttons.NeedsPreview() || m_DummyActions.Pending()) && !g_Config.m_ClDummyHammer && GameClient()->PredictDummy())
	{
		m_QpiDummySlot = Other;
		const auto &Dummy = m_aInputData[Other];
		const int Tick = Client()->PredGameTick(Slot);
		const auto *pSubmitted = Tick < std::numeric_limits<int>::max() && Client()->InputSubmitted(Tick + 1, 0) ? &m_InputOwner.Sampled(Slot) : nullptr;
		auto [Route, Preview] = m_DummyActions.PreviewCopy(Tick, DummyRoute(true), {Slot, m_aInputData[Slot], Input, m_aLastData[Slot]}, Dummy, Buttons, pSubmitted);
		GameClient()->m_FastPractice.PreviewActions(Other, Preview);
		const auto Link = Route.Link(Buttons);
		Changed = Link != m_QpiDummyPreviewLink ||
			  Route.NeedsReplay(Preview, m_QpiDummyPreview, Dummy, HeldAim(GameClient()->m_aLocalIds[Other], Preview));
		m_QpiDummyPreviewLink = Link;
		m_QpiDummyPreview = Preview;
	}

	// 出生切枪只覆盖主号。锁定瞄准后的单纯鼠标移动无需重演。
	if(!GameClient()->m_FastPractice.SuppressingActions(Slot))
		ApplySpawnWeapon(Input);
	// 分身仍由自己的发送条件决定是否采用本次采样。这里只约束主控的物理预览。
	m_aQpi[Slot].AlignHeldAim(Input, m_InputOwner.Sampled(Slot), [&](int Tick) {
		return Tick == Client()->PredGameTick(Slot) && !NeedsPeriodicInput(Input) && Client()->InputSubmitted(Tick, 0);
	});
	auto &Previous = m_aFastInput[Slot];
	Changed |= QmInputActionsChanged(Input, Previous) ||
		   m_aQpi[Slot].ShouldReaim(Input, Previous, m_aLastData[Slot], HeldAim(GameClient()->m_Snap.m_LocalClientId, Input));
	Previous = Input;
	return Changed || OldDummy != m_QpiDummySlot;
}

bool CControls::PreviewDummyInput(CNetObj_PlayerInput &Output, const CNetObj_PlayerInput *pSent, int LocalTee, int DummyTee) const
{
	const auto Route = DummyRoute(true);
	if(DummyTee != m_QpiDummySlot && !Route.Active())
		return false;
	Output = DummyTee == m_QpiDummySlot ? m_QpiDummyPreview : Route.FastPreview(m_aFastInput[LocalTee], m_aFastInput[DummyTee], pSent);
	GameClient()->m_FastPractice.PreviewActions(DummyTee, Output);
	return true;
}
