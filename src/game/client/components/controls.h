/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_CONTROLS_H
#define GAME_CLIENT_COMPONENTS_CONTROLS_H

#include <base/vmath.h>

#include <engine/client.h>
#include <engine/console.h>

#include <generated/protocol.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/dummy_input.h>
#include <game/client/components/qmclient/spawn_weapon.h>
#include <game/client/prediction/qpi_input.h>

#include <optional>

class CControls : public CComponent
{
public:
	float GetMinMouseDistance() const;
	float GetMaxMouseDistance() const;

	enum class EMouseInputType
	{
		ABSOLUTE,
		RELATIVE,
		AUTOMATED,
	};

	enum class EHookReset
	{
		KEEP_HELD,
		KEEP_IF_STILL_HELD,
		RELEASE_HELD,
	};

	vec2 m_aMousePos[NUM_DUMMIES];
	vec2 m_aTargetPos[NUM_DUMMIES];

	EMouseInputType m_aMouseInputType[NUM_DUMMIES];

	int m_aAmmoCount[NUM_WEAPONS];

	int64_t m_LastSendTime;
	CNetObj_PlayerInput m_aInputData[NUM_DUMMIES];
	CNetObj_PlayerInput m_aLastData[NUM_DUMMIES];
	int m_aInputDirectionLeft[NUM_DUMMIES];
	int m_aInputDirectionRight[NUM_DUMMIES];
	int m_aShowHookColl[NUM_DUMMIES];
	int m_aShowWeaponTrajectory[NUM_DUMMIES];

	CNetObj_PlayerInput m_aFastInput[NUM_DUMMIES];
	bool m_aFastInputHookAction[NUM_DUMMIES]{};
	bool m_aFastInputFireAction[NUM_DUMMIES]{};

	CControls();
	int Sizeof() const override { return sizeof(*this); }

	void OnReset() override;
	void OnRelease() override;
	void OnNewSnapshot() override;
	void PrepareInputOwner();
	void OnDummySwap();
	void UpdateFrame();
	std::optional<vec2> SpectatorCursorTarget() const;
	vec2 DisplayCursorWorldPos() const;
	void OnMessage(int MsgType, void *pRawMsg) override;
	bool OnCursorMove(float x, float y, IInput::ECursorType CursorType) override;
	void OnConsoleInit() override;
	virtual void OnPlayerDeath();

	int SnapInput(int *pData, bool Force = false);
	int SnapDummyInput(int *pData, bool Force);
	const CNetObj_PlayerInput &SampledInput(int Slot) const { return m_InputOwner.Sampled(Slot); }
	const CNetObj_PlayerInput *HammerInput(int Slot) const { return m_InputOwner.Hammer(Slot); }
	bool PreviewHammer(int Slot, vec2 Direction, CNetObj_PlayerInput &Output) const
	{
		return m_InputOwner.PreviewHammer(Slot, Direction, Output);
	}
	const CNetObj_PlayerInput &DummyInput(int Slot, bool Hammer) const
	{
		if(const auto *pPacket = Hammer ? HammerInput(Slot) : nullptr)
			return *pPacket;
		return m_aInputData[Slot];
	}
	void RebaseActions(int Slot, const SQmInputCounters &Counters, bool ResetMovement);
	SInputLink SampledDummyLink() const { return m_DummyLink; }
	SInputLink PreviewDummyLink(int Slot) const { return Slot == m_QpiDummySlot ? m_QpiDummyPreviewLink : DummyRoute(true).Link(); }
	static SDummyInputRoute DummyRoute(bool AllowCopy);
	void RecordDummyActions(int Slot, const SDummyInputRoute &Before);
	void ResetDummyInput();
	void OnDummyDisconnect();
	void ClampMousePos();
	static void ResetHeldInput(CNetObj_PlayerInput &LastInput, CNetObj_PlayerInput &Input, EHookReset HookReset, bool RebaseCounters = false)
	{
		LastInput.m_Direction = 0;
		// 打开菜单时三类按键都要松开，防止上次的奇数切枪计数覆盖已经收到的松开。
		const auto Released = RebaseCounters ? SQmInputCounters{} : SQmInputCounters::From(LastInput).Released();
		Released.Store(LastInput);
		LastInput.m_Jump = 0;
		if(HookReset == EHookReset::RELEASE_HELD || (HookReset == EHookReset::KEEP_IF_STILL_HELD && !Input.m_Hook))
			LastInput.m_Hook = 0;
		Input = LastInput;
	}

	void ResetInput(int Dummy, EHookReset HookReset = EHookReset::KEEP_HELD, bool RebaseCounters = false);
	void BeginInputFrame(int MouseSlot, vec2 Before, EMouseInputType Type, vec2 Total);
	void FinishInputFrame();
	bool CanPreviewInput() const;
	void BeginInputEvent(int Slot, const IInput::CEvent &Event);
	void EndInputEvent(int Slot, const IInput::CEvent &Event);
	bool CheckNewInput(bool Precision);
	bool PreviewDummyInput(CNetObj_PlayerInput &Output, const CNetObj_PlayerInput *pSent, int LocalTee, int DummyTee) const;

private:
	// 菜单接管后仍跟踪实体按键的松开，不能把上一包按住的钩子重新挂上。
	bool m_aBoundHook[NUM_DUMMIES]{};
	CQpiInput m_aQpi[NUM_DUMMIES];
	SInputLink m_DummyLink = {};
	SInputLink m_QpiDummyPreviewLink = {};
	CQmDummyInputOwner m_InputOwner;
	CQpiDummyActions m_DummyActions;
	int m_QpiDummySlot = -1;
	CNetObj_PlayerInput m_QpiDummyPreview{};
	bool UpdateFastInput(int Slot, bool Local);
	void ReleaseDummyButtons(int Slot);
	void CancelQpi(int Slot);
	CQpiCursorFrame m_CursorFrame;
	EMouseInputType m_SegmentType = EMouseInputType::ABSOLUTE;
	static float CursorSensitivity(IInput::ECursorType Type);
	int m_PressSlot = -1;
	vec2 m_PressPos = vec2(0, 0);
	CActionAim m_aActionAim[NUM_DUMMIES];
	void StoreActionAim(int Slot, CActionAim::EAction Action);
	int SnapSpectatorInput(int *pData, int Slot, bool Force);
	bool NeedsPeriodicInput(const CNetObj_PlayerInput &Input) const;
	bool SampleAim(int Slot, bool Precision, CNetObj_PlayerInput &Input) const;
	void ClampMousePosition(vec2 &Position) const;
	bool AcceptQpiInput() const;
	void RecordInputEdge(const int *pVariable, bool Pressed);
	void SetInputTarget(CNetObj_PlayerInput &Input, vec2 Pos) const;
	CQmSpawnWeapon m_aSpawnWeapon[NUM_DUMMIES];
	int m_aLastSpawnWeapon[NUM_DUMMIES] = {};
	bool CanSelectSpawnWeapon() const;
	void ApplySpawnWeapon(CNetObj_PlayerInput &Output);

	static void ConKeyInputState(IConsole::IResult *pResult, void *pUserData);
	static void ConKeyInputCounter(IConsole::IResult *pResult, void *pUserData);
	static void ConKeyInputSet(IConsole::IResult *pResult, void *pUserData);
	static void ConKeyInputNextPrevWeapon(IConsole::IResult *pResult, void *pUserData);
	static void ConTpToCursor(IConsole::IResult *pResult, void *pUserData);
	static void ConTpDummyToCursor(IConsole::IResult *pResult, void *pUserData);
	vec2 CursorWorldPos() const;
	void SendPracticeTeleportToCursor(int Conn);
};
#endif
