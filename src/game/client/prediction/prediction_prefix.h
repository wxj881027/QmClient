#ifndef GAME_CLIENT_PREDICTION_PREDICTION_PREFIX_H
#define GAME_CLIENT_PREDICTION_PREDICTION_PREFIX_H

#include <base/system.h>

#include <engine/client/enums.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <array>
#include <cstdint>
#include <optional>

// 常规预测可从已发布的末 tick 继续。外推只接受整段相同的输入，不从中间 tick 续推。
// 保存实际送给角色的值，输入环复用、同 tick 修正和分身开火次序都必须参与比较。
class CPredictionPrefix
{
public:
	static constexpr int CAPACITY = 2 * SERVER_TICK_SPEED;

	struct SHistory
	{
		uint64_t m_Main;
		uint64_t m_Dummy;

		bool Matches(SHistory Other, bool WithDummy) const
		{
			return m_Main != 0 && m_Main == Other.m_Main && (!WithDummy || (m_Dummy != 0 && m_Dummy == Other.m_Dummy));
		}
	};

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

		// 同样外推一拍时，QPI 和普通快速输入的取样点不同；开火预测也决定是否需要保留两段射击。
		bool m_QpiActive = false;
		bool m_QpiShots = false;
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

	// 同一环槽可能被另一拍覆盖。常规世界、预览和重新调度必须检查同一对端点。
	struct SPreInputChange
	{
		int m_Tick;
		int m_ReplacedTick;

		bool Touches(int64_t First, int64_t Last) const
		{
			return (m_Tick >= First && m_Tick <= Last) || (m_ReplacedTick >= First && m_ReplacedTick <= Last);
		}

		bool AffectsPreview(int Snapshot, int Regular, int PreviewTicks) const
		{
			return Snapshot >= 0 && Regular >= Snapshot && Touches(int64_t(Snapshot) + 1, int64_t(Regular) + PreviewTicks);
		}
	};

	void OnPreInput(SPreInputChange Change)
	{
		if(!m_Context || (m_Context->m_ClAntiPingPreInput && Change.Touches(m_Context->m_FirstTick, m_LastTick)))
			Invalidate();
		else if(m_HasFastInput && m_Context->m_ClAntiPingPreInput &&
			Change.Touches(int64_t(m_LastTick) + 1, int64_t(m_LastTick) + m_Context->m_FastTicks))
			m_HasFastInput = false;
	}

	uint64_t Revision() const { return m_Revision; }
	bool HasFastInput() const { return m_Context && m_HasFastInput; }
	bool HasSmoothingCopy() const { return m_Context && m_HasSmoothingCopy; }

	bool InputsMatch(int Offset, const CNetObj_PlayerInput *pMain, const CNetObj_PlayerInput *pDummy, bool DummyFirst = false, SInputLink PreviewLink = {}) const
	{
		if(Offset < 0 || Offset >= CAPACITY)
			return false;
		const SInputs &Inputs = m_aInputs[Offset];
		return Inputs.m_DummyFirst == DummyFirst && Inputs.m_PreviewLink == PreviewLink && Inputs.m_Main.Matches(pMain) && Inputs.m_Dummy.Matches(pDummy);
	}

	template<typename TRange>
	bool CanResume(const SContext &Context, int LastPublishedTick, int RegularTick, const TRange &Main, const TRange *pDummy, SHistory History = {}) const
	{
		if(!m_Context || *m_Context != Context || m_LastTick != LastPublishedTick || m_LastTick > RegularTick)
			return false;
		// 未提交新输入时整个区间不可变。写入过新包也可能只影响未来，仍按值核对历史部分。
		if(m_History.Matches(History, Context.m_PredictDummy))
			return true;
		for(int Tick = Context.m_FirstTick; Tick <= m_LastTick; ++Tick)
		{
			if(!InputsMatch(Tick - Context.m_FirstTick, Main.Get(Tick), pDummy ? pDummy->Get(Tick) : nullptr))
				return false;
		}
		return true;
	}

	void Record(int Offset, const CNetObj_PlayerInput *pMain, const CNetObj_PlayerInput *pDummy, bool DummyFirst = false, SInputLink PreviewLink = {})
	{
		dbg_assert(Offset >= 0 && Offset < CAPACITY, "Prediction input outside prefix");
		SInputs &Inputs = m_aInputs[Offset];
		Inputs.m_Main.Set(pMain);
		Inputs.m_Dummy.Set(pDummy);
		Inputs.m_DummyFirst = DummyFirst;
		Inputs.m_PreviewLink = PreviewLink;
	}

	// 调用方在开始写入前撤销上一轮发布。失败、中断或中途收到消息均不发布半份区间。
	void Publish(const SContext &Context, int LastTick, uint64_t Revision, bool HasSmoothingCopy, bool HasFastInput = false, SHistory History = {})
	{
		// QPI 可直接从已确认的服务器世界分叉。此时常规前缀没有输入，槽 0 只属于预览。
		const bool SnapshotBase = Context.m_QpiActive && Context.m_FastTicks == 1 && HasFastInput &&
					  static_cast<int64_t>(LastTick) + 1 == Context.m_FirstTick;
		if(Revision != m_Revision || (LastTick < Context.m_FirstTick && !SnapshotBase) ||
			static_cast<int64_t>(LastTick) - Context.m_FirstTick >= CAPACITY)
			return;
		m_Context = Context;
		m_History = History;
		m_LastTick = LastTick;
		m_HasSmoothingCopy = HasSmoothingCopy;
		m_HasFastInput = HasFastInput && Context.m_FastTicks > 0 && static_cast<int64_t>(LastTick) + Context.m_FastTicks - Context.m_FirstTick < CAPACITY;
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
		bool m_DummyFirst = false;
		SInputLink m_PreviewLink = {};
	};
	uint64_t m_Revision = 0;
	int m_LastTick = -1;
	bool m_HasSmoothingCopy = false;
	bool m_HasFastInput = false;
	SHistory m_History{};
	std::optional<SContext> m_Context;
	std::array<SInputs, CAPACITY> m_aInputs;
};

#endif
