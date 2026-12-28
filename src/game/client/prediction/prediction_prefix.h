#ifndef GAME_CLIENT_PREDICTION_PREDICTION_PREFIX_H
#define GAME_CLIENT_PREDICTION_PREDICTION_PREFIX_H

#include <base/system.h>

#include <engine/shared/config.h>
#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <array>
#include <cstdint>
#include <optional>

// 仅指向当前快照中已经完成的常规预测区间。保存输入值而非输入环地址，
// 同一槽位被复用、无输入变为输入、同 tick 修正都必须从快照重演。
class CPredictionPrefix
{
public:
	static constexpr int CAPACITY = 2 * SERVER_TICK_SPEED;

	struct SContext
	{
		int m_FirstTick;
		int m_TickSpeed;
		int m_LocalClientId;
		int m_MainId;
		int m_DummyId;
		bool m_DummyConnected;
		bool m_PredictDummy;
		bool m_Swapping;
		bool m_AntiPingPlayers;
		int m_FastTicks;
		int m_FastTicksOthers;
		// 允许冻结移动时，分界 tick 会随常规预测终点变化。
		int m_FreezeBoundary;

		int m_ClDummy = g_Config.m_ClDummy;
		int m_ClPredict = g_Config.m_ClPredict;
		int m_ClPredictFreeze = g_Config.m_ClPredictFreeze;
		int m_ClAntiPingPlayers = g_Config.m_ClAntiPingPlayers;
		int m_ClAntiPingPreInput = g_Config.m_ClAntiPingPreInput;
		int m_SndEnable = g_Config.m_SndEnable;
		int m_QmRemoveAnti = g_Config.m_QmRemoveAnti;
		int m_QmAntiPingImproved = g_Config.m_QmAntiPingImproved;
		int m_QmUnfreezeLagDelayTicks = g_Config.m_QmUnfreezeLagDelayTicks;
		int m_SvDeepfly = g_Config.m_SvDeepfly;
		int m_SvDraggerRange = g_Config.m_SvDraggerRange;
		int m_SvFreezeDelay = g_Config.m_SvFreezeDelay;
		int m_SvHit = g_Config.m_SvHit;
		int m_SvOldTeleportHook = g_Config.m_SvOldTeleportHook;
		int m_SvOldTeleportWeapons = g_Config.m_SvOldTeleportWeapons;
		int m_SvTeleportHoldHook = g_Config.m_SvTeleportHoldHook;
		int m_SvTeleportLoseWeapons = g_Config.m_SvTeleportLoseWeapons;
		bool operator==(const SContext &) const = default;
	};

	void Invalidate()
	{
		m_Context.reset();
		++m_Revision;
	}

	// 未来输入会在后续 tick 正常读取。覆盖旧记录时同时检查回绕前的 tick，
	// 避免保留一段已经失去原始输入的预测。发布过程中收到消息仍保守撤销。
	void OnPreInput(int Tick, int ReplacedTick)
	{
		if(!m_Context || (m_Context->m_ClAntiPingPreInput &&
			((Tick >= m_Context->m_FirstTick && Tick <= m_LastTick) ||
				(ReplacedTick >= m_Context->m_FirstTick && ReplacedTick <= m_LastTick))))
			Invalidate();
	}

	uint64_t Revision() const { return m_Revision; }
	bool HasSmoothingCopy() const { return m_Context && m_HasSmoothingCopy; }

	bool InputsMatch(int Offset, const CNetObj_PlayerInput *pMain, const CNetObj_PlayerInput *pDummy) const
	{
		if(Offset < 0 || Offset >= CAPACITY)
			return false;
		const SInputs &Inputs = m_aInputs[Offset];
		return Inputs.m_Main.Matches(pMain) && Inputs.m_Dummy.Matches(pDummy);
	}

	template<typename TRange>
	bool CanResume(const SContext &Context, int LastPublishedTick, int RegularTick, const TRange &Main, const TRange *pDummy) const
	{
		if(!m_Context || *m_Context != Context || m_LastTick != LastPublishedTick || m_LastTick > RegularTick)
			return false;
		for(int Tick = Context.m_FirstTick; Tick <= m_LastTick; ++Tick)
		{
			if(!InputsMatch(Tick - Context.m_FirstTick, Main.Get(Tick), pDummy ? pDummy->Get(Tick) : nullptr))
				return false;
		}
		return true;
	}

	void Record(int Offset, const CNetObj_PlayerInput *pMain, const CNetObj_PlayerInput *pDummy)
	{
		dbg_assert(Offset >= 0 && Offset < CAPACITY, "Prediction input outside prefix");
		SInputs &Inputs = m_aInputs[Offset];
		Inputs.m_Main.Set(pMain);
		Inputs.m_Dummy.Set(pDummy);
	}

	// 调用方在开始写入前撤销上一轮发布。失败、中断或中途收到消息均不发布半份区间。
	void Publish(const SContext &Context, int LastTick, uint64_t Revision, bool HasSmoothingCopy)
	{
		if(Revision != m_Revision || LastTick < Context.m_FirstTick || LastTick - Context.m_FirstTick >= CAPACITY)
			return;
		m_Context = Context;
		m_LastTick = LastTick;
		m_HasSmoothingCopy = HasSmoothingCopy;
	}

private:
	struct SInput
	{
		CNetObj_PlayerInput m_Value;
		bool m_Present = false;

		bool Matches(const CNetObj_PlayerInput *pInput) const
		{
			return pInput ? m_Present && mem_comp(&m_Value, pInput, sizeof(m_Value)) == 0 : !m_Present;
		}
		void Set(const CNetObj_PlayerInput *pInput)
		{
			m_Present = pInput != nullptr;
			if(pInput)
				m_Value = *pInput;
		}
	};

	struct SInputs
	{
		SInput m_Main;
		SInput m_Dummy;
	};
	uint64_t m_Revision = 0;
	int m_LastTick = -1;
	bool m_HasSmoothingCopy = false;
	std::optional<SContext> m_Context;
	std::array<SInputs, CAPACITY> m_aInputs;
};

#endif
