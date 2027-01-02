#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SMOOTHNESS_PROBE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SMOOTHNESS_PROBE_H

#include "smoothness_samples.h"

#include <base/time.h>
#include <base/vmath.h>

class CCharacter;
class IClient;
struct SQpiOutcome;
struct CNetObj_Character;
struct CNetObj_PlayerInput;
class IGraphics;
class IEngineGraphics;

namespace qm_smoothness
{
	// 仅图形线程写入。主线程只在图形后端退出后读取，不为测量等待 GPU。
	struct SPresent
	{
		uint64_t m_BeginCounter = 0;
		uint64_t m_EndCounter = 0;
		int64_t m_ReturnNs = 0;
		bool m_Success = false;
		SGpuTarget m_Gpu;

		void Finish(uint64_t Counter, bool Success)
		{
			m_EndCounter = Counter;
			m_ReturnNs = time_get_impl();
			m_Success = Success;
		}
	};

	inline SPresent *g_pPresent = nullptr;
	inline CInputSamples g_Input;

	inline SLoop g_Loop;
	void Begin(IClient &Client, IEngineGraphics &Graphics, int Dummy, bool Motion, int InputMode);
	void InputSent(int Slot, int Tick, int64_t At, const CNetObj_PlayerInput &Input);
	void InputFeedback(int Slot, int Tick, int64_t Sent, int64_t Received, int MarginMs, int LeftMs);
	void HookDrawn(int Id, bool Local, vec2 Origin, vec2 Tip);
	void HammerDrawn(int Id, bool Local, float Phase);
	void Camera(vec2 Center);
	enum class EFilter
	{
		NONE,
		HISTORY,
		DIRECTION,
	};
	void FilterPosition(int Id, EFilter Filter, vec2 Phases, vec2 Input);
	void Prediction(int Slot, int Id, int SnapshotTick, int Tick, float Lead, const CCharacter &Regular, const CCharacter *pAhead,
		uint64_t Revision, const CNetObj_PlayerInput &Input);
	void ConfirmPrediction(int Slot, int Id, int Tick, const SQpiOutcome &Actual);
	void ResetPrediction();
	void Player(IGraphics &Graphics, int Id, bool Local, bool Predicted, bool Snapshot, vec2 Position, vec2 Velocity, bool Ground, const CNetObj_Character &Character, float Phase, bool Frozen);
	void Cursor(int Dummy);
	void ArmSwap();
	void End();
	void Flush();
}

#endif
