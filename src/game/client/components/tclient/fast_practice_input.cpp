/* Copyright © 2026 BestProject Team */
// 快速练习的输入处理：真实服务器输入锁、缓冲输入清理、分身/本体输入过滤。
// 与预测循环分开，输入规则只在这里维护。

#include "fast_practice.h"

#include <engine/shared/config.h>

#include <game/client/components/qmclient/practice_branch_state.h>
#include <game/client/gameclient.h>
#include <game/client/prediction/entities/character.h>

#include <algorithm>

void CFastPractice::ReleaseBufferedInputState()
{
	auto &Controls = GameClient()->m_Controls;
	for(int Conn = 0; Conn < NUM_DUMMIES; ++Conn)
		Controls.RebaseActions(Conn, SQmInputCounters::From(Controls.SampledInput(Conn)).Released(), true);
}

void CFastPractice::ReleaseBufferedActionInputState(EInputWorld World)
{
	for(int Conn = 0; Conn < NUM_DUMMIES; ++Conn)
	{
		// 练习和实战的开火与滚轮计数互不相通。重开、回锚和旁观返回以练习角色为准。
		auto Released = m_InputLock.Released(Conn);
		if(World == EInputWorld::PRACTICE && m_PracticeWorldInitialized)
		{
			const int Id = Conn == m_EnableLocalConn ? m_EnableLocalClientId : m_EnableDummyClientId;
			if(CCharacter *pChar = m_PracticeBaseWorld.GetCharacterById(Id))
				Released = SQmInputCounters::From(*pChar->LatestInput()).Released();
		}
		auto &Controls = GameClient()->m_Controls;
		const bool Held = (Controls.m_aInputData[Conn].m_Fire & 1) != 0;
		Controls.RebaseActions(Conn, Released, false);
		// 计数已经换回实战，仍按住的实体键只用于等待松开，不能写回历史输入。
		if(World == EInputWorld::SERVER && Held && m_InputLock.HasLockedInput(Conn))
			Controls.m_aInputData[Conn].m_Fire |= 1;
		if(World == EInputWorld::PRACTICE && m_InputLock.HasLockedInput(Conn))
			m_InputLock.BeginPracticeSuppression(Conn, Released, 2);
	}
}

void CFastPractice::CapturePracticeInputFilterStates(bool PreserveHeldHook)
{
	for(int Slot = 0; Slot < NUM_DUMMIES; Slot++)
	{
		CNetObj_PlayerInput Input = GameClient()->m_Controls.m_aInputData[Slot];
		int Left = 0;
		int Right = 0;
		if(Slot == g_Config.m_ClDummy)
		{
			Left = GameClient()->m_Controls.m_aInputDirectionLeft[Slot];
			Right = GameClient()->m_Controls.m_aInputDirectionRight[Slot];
		}
		else if(Input.m_Direction < 0)
		{
			Left = 1;
		}
		else if(Input.m_Direction > 0)
		{
			Right = 1;
		}

		SPracticeInputFilterState State;
		State.m_LeftHeld = Left != 0;
		State.m_LeftReleased = !State.m_LeftHeld;
		State.m_RightHeld = Right != 0;
		State.m_RightReleased = !State.m_RightHeld;
		State.m_JumpReleased = Input.m_Jump == 0;
		const int ClientId = GameClient()->m_aLocalIds[Slot];
		CCharacter *pCharacter = ClientId >= 0 ? m_PracticeBaseWorld.GetCharacterById(ClientId) : nullptr;
		const bool KeepAttachedHook = PreserveHeldHook && pCharacter && pCharacter->Core()->m_HookState == HOOK_GRABBED;
		State.m_Hook.Capture(Input.m_Hook, KeepAttachedHook);
		m_aPracticeInputFilterStates[Slot] = State;
	}
}

void CFastPractice::PreserveCurrentPracticeInputFilterStates()
{
	for(auto &State : m_aPracticeInputFilterStates)
	{
		State.m_LeftReleased = true;
		State.m_RightReleased = true;
		State.m_JumpReleased = true;
		State.m_Hook.Reset();
	}
}

void CFastPractice::FilterPracticeInput(CNetObj_PlayerInput &Input, int Slot, bool Commit)
{
	if(Slot < 0 || Slot >= NUM_DUMMIES)
		return;

	// 预览可能在一次预测中多次读取。消耗动作只发生在控制层真实采样时。
	m_InputLock.Preview(Slot, Input);
	SPracticeInputFilterState State = m_aPracticeInputFilterStates[Slot];
	int LiveLeft = 0;
	int LiveRight = 0;
	if(Slot == g_Config.m_ClDummy)
	{
		LiveLeft = GameClient()->m_Controls.m_aInputDirectionLeft[Slot];
		LiveRight = GameClient()->m_Controls.m_aInputDirectionRight[Slot];
	}
	else if(GameClient()->m_Controls.m_aInputData[Slot].m_Direction < 0)
	{
		LiveLeft = 1;
	}
	else if(GameClient()->m_Controls.m_aInputData[Slot].m_Direction > 0)
	{
		LiveRight = 1;
	}

	if(State.m_LeftHeld && !State.m_LeftReleased)
	{
		if(LiveLeft == 0)
			State.m_LeftReleased = true;
		else
			LiveLeft = 0;
	}
	if(State.m_RightHeld && !State.m_RightReleased)
	{
		if(LiveRight == 0)
			State.m_RightReleased = true;
		else
			LiveRight = 0;
	}
	if(Slot == g_Config.m_ClDummy || (State.m_LeftHeld && !State.m_LeftReleased) || (State.m_RightHeld && !State.m_RightReleased))
		Input.m_Direction = LiveRight - LiveLeft;

	if(!State.m_JumpReleased)
	{
		if(GameClient()->m_Controls.m_aInputData[Slot].m_Jump == 0)
			State.m_JumpReleased = true;
	}
	if(!State.m_JumpReleased)
	{
		if(Input.m_Jump != 0)
			Input.m_Jump = 0;
	}
	Input.m_Hook = State.m_Hook.Filter(Input.m_Hook, GameClient()->m_Controls.m_aInputData[Slot].m_Hook);

	if(Commit)
		m_aPracticeInputFilterStates[Slot] = State;
}

void CFastPractice::OnDummyDisconnect()
{
	// 另一条连接仍在发送，计数和持续按住的输入都属于它，不能跟着断开的分身归零。
	m_InputLock.Forget(IClient::CONN_DUMMY);
	m_aPracticeInputFilterStates[IClient::CONN_DUMMY] = {};
}

void CFastPractice::InvalidateBufferedInputState()
{
	ReleaseBufferedInputState();
	m_InputLock = {};
}

void CFastPractice::CaptureServerLockedInputs()
{
	for(int Slot = 0; Slot < NUM_DUMMIES; Slot++)
	{
		if(Slot == IClient::CONN_DUMMY && !Client()->DummyConnected())
			continue;
		// 练习中接入分身时，主角色继续沿用进入练习前锁定的输入。
		if(!QmPracticeShouldCaptureServerLockedInput(m_Enabled, m_InputLock.HasLockedInput(Slot), GameClient()->m_aLocalIds[Slot], m_EnableLocalClientId))
			continue;

		CNetObj_PlayerInput Input = {};
		if(Slot == g_Config.m_ClDummy)
		{
			Input = GameClient()->m_Controls.m_aInputData[Slot];
			Input.m_Direction = GameClient()->m_Controls.m_aInputDirectionRight[Slot] - GameClient()->m_Controls.m_aInputDirectionLeft[Slot];
		}
		else
		{
			Input = GameClient()->m_Controls.DummyInput(Slot, g_Config.m_ClDummyHammer);
		}

		// 进入练习时把当前可见武器作为一次直接选择发给服务器。练习期间本体
		// 输入被锁定，服务器不会自己切枪；不补这一下，客户端预测里刚切出的
		// 锤子会在退出练习后丢失，退回服务器快照里的手枪。
		int WantedWeapon = 0;
		const int ClientId = GameClient()->m_aLocalIds[Slot];
		if(ClientId >= 0 && ClientId < MAX_CLIENTS)
		{
			const CCharacterCore &Predicted = GameClient()->m_aClients[ClientId].m_Predicted;
			if(Predicted.m_ActiveWeapon >= 0 && Predicted.m_ActiveWeapon < NUM_WEAPONS &&
				Predicted.m_aWeapons[Predicted.m_ActiveWeapon].m_Got)
				WantedWeapon = Predicted.m_ActiveWeapon + 1;
		}
		// 保留当前瞄准与挂钩，计数则从这条连接真正采样过的输入接续。
		const auto Previous = m_Enabled ? m_InputLock.Released(Slot) : SQmInputCounters::From(GameClient()->m_Controls.SampledInput(Slot));
		Previous.Store(Input);
		m_InputLock.Capture(Slot, Input, WantedWeapon);
		m_InputLock.RequestSend(Slot);
	}
}

void CFastPractice::SamplePracticeInputs()
{
	// 复用控制层的准星、菜单、分身同步和自动锤处理。即使这次无需发包，
	// 当前输入也已更新，分支可以直接读取。网络只保留各连接的待发送标志。
	int aData[MAX_INPUT_SIZE];
	if(GameClient()->SnapPlayerInput(aData, false, false))
		m_InputLock.RequestSend(g_Config.m_ClDummy);
	if(Client()->DummyConnected() && GameClient()->SnapPlayerInput(aData, true, false))
		m_InputLock.RequestSend(!g_Config.m_ClDummy);
}

int CFastPractice::SnapServerInput(int *pData, bool Dummy, bool Force)
{
	const int Slot = g_Config.m_ClDummy ^ (int)Dummy;
	if(Dummy && GameClient()->m_aLocalIds[Slot] < 0)
		return 0;
	CNetObj_PlayerInput Input;
	if(!m_InputLock.TakeServerInput(Slot, Force && (!Dummy || !g_Config.m_ClDummyHammer), Input))
		return 0;
	if(qm_mobile_spectator::PlatformSupported() && qm_mobile_spectator::Enabled())
		qm_mobile_spectator::NeutralizeGameplayInput(Input, Input);
	mem_copy(pData, &Input, sizeof(Input));
	return sizeof(Input);
}

CPracticeInputLock::SActionSample CFastPractice::BeginActionSample(int Slot, CNetObj_PlayerInput &Physical, bool AutomaticHammer)
{
	if(!m_InputLock.HasWindow(Slot))
		return {};
	// 一次卡帧可能补多个练习步。实际按键只采一次，后续步不能再次消费被拦下的计数。
	if(m_Enabled)
		return m_InputLock.Consume(Slot, Physical, m_Clock.Tick(), false, static_cast<int64_t>(m_Clock.Tick()) - m_PracticeBaseWorld.GameTick());
	// 自动锤是合成按下，没有对应的实体松键事件。等窗口结束再生成下一轮锤包。
	return m_InputLock.Consume(Slot, Physical, Client()->PredGameTick(g_Config.m_ClDummy), !AutomaticHammer);
}
