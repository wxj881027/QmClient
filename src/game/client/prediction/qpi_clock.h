#ifndef GAME_CLIENT_PREDICTION_QPI_CLOCK_H
#define GAME_CLIENT_PREDICTION_QPI_CLOCK_H

#include "qpi_outcome.h"

#include <engine/shared/protocol.h>

#include <game/client_id_set.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <optional>

// 网络发包时钟由引擎维护。此处只选取相邻两条真实物理轨迹的显示时刻，绝不改变输入 tick。
class CQpiClock
{
	static constexpr int CAPACITY = 2 * SERVER_TICK_SPEED;
	// 每拍只保存与本地操作真正相连的角色。满载时只淘汰最早的关联样本。
	static constexpr int PEER_CAPACITY = MAX_CLIENTS + CAPACITY * 2;
	static_assert(PEER_CAPACITY <= std::numeric_limits<uint16_t>::max());

	struct SEntry
	{
		SQpiOutcome m_Outcome{};
		uint16_t m_FirstPeer = 0;
		uint16_t m_PeerCount = 0;
	};
	struct SPull
	{
		SQpiOutcome m_Outcome{};
		int m_Peer = -1;
		uint16_t m_Generation = 0;
		bool m_HookedLocal = false;
	};
	struct SPeer
	{
		// 远端反打只有实际改变了本地运动才影响本地提前量。救援和反向挂钩还需要核对对方的状态。
		SQpiFreeze m_Freeze{};
		int m_Tick = -1;
		uint16_t m_Id = 0;
		uint16_t m_Generation = 0;
		bool m_HookedLocal = false;
	};

	// 切换视角只清连续的时刻表，旧的结果和关联范围随之不可见。玩家重生只更新自己的代数。
	std::array<int, CAPACITY> m_aTicks;
	std::array<uint16_t, MAX_CLIENTS> m_aPeerGenerations{};
	std::array<SEntry, CAPACITY> m_aHistory{};
	std::array<SPeer, PEER_CAPACITY> m_aPeers{};
	std::array<SPull, CAPACITY> m_aPulls{};
	int m_NextPeer = 0;

	// 相同的抖动不应因发包频率或服务器一次下发几拍快照而残留不同的时长。
	// 两次观测之间直接按经过的逻辑 tick 衰减，暂停时不会按渲染帧反复扣减。
	struct SRisk
	{
		float m_Value = 0.0f;
		int m_Tick = -1;

		float At(int Tick, float PerTick) const
		{
			if(m_Value == 0.0f || Tick <= m_Tick)
				return m_Value;
			const int64_t Elapsed = static_cast<int64_t>(Tick) - m_Tick;
			if(Elapsed >= CAPACITY)
				return 0.0f;
			float Value = m_Value;
			for(int Steps = static_cast<int>(Elapsed); Steps > 0; Steps >>= 1)
			{
				if(Steps & 1)
					Value *= PerTick;
				PerTick *= PerTick;
			}
			return Value;
		}

		void Observe(int Tick, float Value, float PerTick)
		{
			m_Value = std::max(Value, At(Tick, PerTick));
			m_Tick = std::max(m_Tick, Tick);
		}
	};
	static constexpr float CORRECTION_DECAY = 0.95f;
	// 同一段牵引中，已消失的受力偏差只短暂影响预览。连续分歧会在每次快照重新确认。
	static constexpr float CONTACT_DECAY = 0.75f;
	static constexpr float ARRIVAL_DECAY = 0.925f;
	static constexpr float BRANCH_DECAY = 0.75f;
	static constexpr float ARRIVAL_WEIGHT = 0.75f;
	static constexpr float UNCONFIRMED_WEIGHT = 0.10f;
	static constexpr float MIN_RISK = 0.01f;
	static constexpr int CONFIRMED_TICKS = SERVER_TICK_SPEED / 2;
	static_assert(BRANCH_DECAY <= ARRIVAL_WEIGHT);
	// 控制视觉时钟速度，正常操作无需变速。校正最多每拍收回 1.25ms，恢复最多每拍 0.625ms。
	static constexpr float MAX_RETREAT = 1.0f / 16.0f;
	static constexpr float MAX_RECOVERY = 1.0f / 32.0f;
	int m_Slot = -1;
	int m_LocalId = -1;
	int m_Snapshot = -1;
	int m_LastTiming = -1;
	SRisk m_Correction;
	SRisk m_Contact;
	float m_ContactDecay = CONTACT_DECAY;
	SRisk m_ArrivalRisk;

	// 多拍追帧只复制这几个数。整次重演成功前，不改变正在显示的插值端点。
	struct SLead
	{
		SRisk m_Divergence;
		int m_Predicted = -1;
		float m_Start = 1.0f;
		float m_End = 1.0f;
	};
	SLead m_Lead;

	// 手动减少冻结预测或等待锤醒时，显示时间可能从提前一拍跨到若干拍以前。
	// 连续两拍共享交接端点。只沿实际物理轨迹改变采样时间，不在两个位置之间抄近路。
	struct SFreezeTransition
	{
		int m_Tick = -1;
		float m_Start = 0.0f;
		float m_End = 0.0f;
		bool m_Frozen = false;
		bool m_Passive = false;

		void Publish(const SLead &Lead, std::optional<float> Lag, bool First, bool Passive)
		{
			const int Tick = Lead.m_Predicted;
			if(!Lag && !m_Frozen && !m_Passive && Tick != m_Tick)
			{
				m_Tick = -1;
				return;
			}

			constexpr float RETREAT = 0.25f;
			const float Target = Lag ? -std::max(0.0f, *Lag) : Lead.m_End;
			const bool Recover = Passive && m_Passive;
			const bool TakeOver = !Passive && m_Passive && !Lag;
			if(Tick != m_Tick)
			{
				const int64_t Steps = static_cast<int64_t>(Tick) - m_Tick;
				if(First && Lag && !Passive)
					m_Start = Target; // 切入已经冻结的角色，不能借用另一个角色的提前量。
				else if(m_Tick >= 0 && Steps == 1)
					m_Start = m_End;
				else if((Lag || Recover) && (m_Frozen || m_Passive) && m_Tick >= 0 && Steps > 1 && Steps < CAPACITY)
				{
					const float Limit = RETREAT * static_cast<float>(Steps - 1);
					m_Start = Recover ? std::clamp(Target, m_End - Limit, m_End + Limit) : std::max(Target, m_End - Limit);
				}
				else
					m_Start = Lead.m_Start;
				m_Tick = Tick;
			}
			m_Passive = Passive && (Lag.has_value() || Recover);
			if(m_Passive)
			{
				// 迟到的锤醒可能已经过去好几拍。没有本地操作时沿重演后的轨迹追上，避免跳过松钩。
				m_End = std::clamp(Target, m_Start - RETREAT, m_Start + RETREAT);
				m_Passive = Lag.has_value() || m_End != Target;
			}
			else if(Lag)
			{
				// 进入冻结时每拍最多收回四分之一拍，持续移动中的镜头不会整拍回拨。
				m_End = std::max(Target, m_Start - RETREAT);
			}
			else
			{
				// 解冻首拍立刻恢复可操作的物理区间，不能把旧冻结延迟施加给刚按下的键。
				m_Start = TakeOver ? Lead.m_Start : std::max(0.0f, m_Start);
				m_End = Lead.m_End;
			}
			m_Frozen = Lag.has_value();
		}
	};
	SFreezeTransition m_Freeze;

	struct SRescueInput
	{
		int m_Tick;
		float m_Age;
	};
	std::array<SRescueInput, MAX_CLIENTS> m_aRescueInputs{};
	CClientIdSet m_RescueOwners;

	struct SAdvance
	{
		SLead m_Lead;
		SFreezeTransition m_Freeze;
	};

	float RiskAt(int Tick, float Difference) const
	{
		// 反打、跳跃、松钩本来就会和“再按一拍”得到不同轨迹。只要服务器持续
		// 确认本地结果且输入按时到达，就不因玩家主动改变操作而让镜头减速。
		const auto Recent = [Tick](int Sample) {
			return Sample >= 0 && static_cast<int64_t>(Tick) - Sample <= CONFIRMED_TICKS;
		};
		const float Correction = std::max(m_Correction.At(Tick, CORRECTION_DECAY), m_Contact.At(Tick, m_ContactDecay));
		const float Arrival = m_ArrivalRisk.At(Tick, ARRIVAL_DECAY);
		const float Observed = std::max(Correction, Arrival);
		const bool Confirmed = Recent(m_Correction.m_Tick) && Recent(m_LastTiming);
		// 实际分歧和迟到共同决定分支结果的权重。回报不足时保留小幅预警，
		// 证据稳定后消除指数衰减的尾巴，让提前量准确回到一拍。
		const float ConfidenceRisk = Confirmed ? Observed : std::max(Observed, UNCONFIRMED_WEIGHT);
		const float Risk = std::max({Correction, Arrival * ARRIVAL_WEIGHT, Difference * ConfidenceRisk});
		return Risk < MIN_RISK ? 0.0f : Risk;
	}

public:
	CQpiClock() { m_aTicks.fill(-1); }

	void Reset()
	{
		if(m_Slot < 0)
			return;
		m_aTicks.fill(-1);
		m_NextPeer = 0;
		m_Slot = -1;
		m_LocalId = -1;
		m_Snapshot = -1;
		m_LastTiming = -1;
		m_Correction = {};
		m_Contact = {};
		m_ContactDecay = CONTACT_DECAY;
		m_ArrivalRisk = {};
		m_Lead = {};
		m_Freeze = {};
		m_RescueOwners.clear();
	}

	bool Bind(int Slot, int LocalId, int Snapshot, int Predicted = -1)
	{
		// 网络时钟可能在快照仍向前推进时单独回拨。旧分支的误差与回包不能压住新时间线。
		if(m_Slot != Slot || m_LocalId != LocalId || Snapshot < m_Snapshot || (int64_t)Snapshot - m_Snapshot >= CAPACITY ||
			(Predicted >= 0 && Predicted < m_Lead.m_Predicted))
		{
			Reset();
			m_Slot = Slot;
			m_LocalId = LocalId;
			m_Snapshot = Snapshot > 0 ? Snapshot - 1 : -1;
			return true;
		}
		return false;
	}

	void Disconnect(int Slot, int Id)
	{
		if(m_Slot == Slot)
			Reset();
		else if(Id >= 0 && Id != m_LocalId)
			Forget(Id);
	}

	template<typename F>
	bool Record(int Tick, F &&Read)
	{
		if(Tick < 0 || Tick <= m_Snapshot || (int64_t)Tick - m_Snapshot >= CAPACITY)
			return false;
		const int Slot = Tick % CAPACITY;
		// 同一 tick 收到更晚的消息后会重预测，不能用校正过的结果覆盖首次预测。
		if(m_aTicks[Slot] == Tick)
			return false;
		m_aHistory[Slot] = {Read(), static_cast<uint16_t>(m_NextPeer), 0};
		m_aPulls[Slot].m_Peer = -1;
		m_aTicks[Slot] = Tick;
		return true;
	}

	void RecordPeer(int Tick, int Id, const SQpiOutcome &Outcome)
	{
		if(Tick < 0 || Tick <= m_Snapshot || Id == m_LocalId || Id < 0 || Id >= MAX_CLIENTS)
			return;
		const int Slot = Tick % CAPACITY;
		auto &Entry = m_aHistory[Slot];
		if(m_aTicks[Slot] != Tick || Entry.m_PeerCount >= MAX_CLIENTS ||
			(Entry.m_FirstPeer + Entry.m_PeerCount) % PEER_CAPACITY != m_NextPeer)
			return;
		m_aPeers[m_NextPeer] = {Outcome.m_Freeze, Tick, static_cast<uint16_t>(Id), m_aPeerGenerations[Id], Outcome.m_HookedPlayer == m_LocalId};
		m_NextPeer = (m_NextPeer + 1) % PEER_CAPACITY;
		++Entry.m_PeerCount;
	}

	// 仅当常规世界重演了同一拍的双人牵引时，另存最新结果。初次预测始终留作误差上界。
	template<typename F>
	void ReplayPull(int Tick, int Target, const CClientIdSet &Incoming, F &&Read)
	{
		if(Tick <= m_Snapshot || Tick < 0 || m_aTicks[Tick % CAPACITY] != Tick)
			return;
		const int Slot = Tick % CAPACITY;
		auto &Pull = m_aPulls[Slot];
		Pull.m_Peer = -1;
		const auto &Entry = m_aHistory[Slot];
		if(Entry.m_PeerCount > 1)
			return;
		int PeerId = Target;
		for(int Id : Incoming)
		{
			if(PeerId >= 0 && PeerId != Id)
				return;
			PeerId = Id;
		}
		if(Entry.m_PeerCount)
		{
			const auto &Before = m_aPeers[Entry.m_FirstPeer];
			// 对方已松钩时仍需核对原目标，不能把换人或编号复用当成同一次牵引。
			if(Before.m_Tick != Tick || Before.m_Generation != m_aPeerGenerations[Before.m_Id] || (PeerId >= 0 && Before.m_Id != PeerId))
				return;
			if(PeerId < 0 && Before.m_HookedLocal)
				PeerId = Before.m_Id;
		}
		if(PeerId >= 0 && PeerId < MAX_CLIENTS && PeerId != m_LocalId)
			Pull = {Read(), PeerId, m_aPeerGenerations[PeerId], Incoming.contains(PeerId)};
	}

	void Forget(int Id)
	{
		m_RescueOwners.erase(Id);
		if(m_Slot < 0)
			return;
		if(Id == m_LocalId)
			Reset();
		else if(Id >= 0 && Id < MAX_CLIENTS && ++m_aPeerGenerations[Id] == 0)
		{
			// 极端情况下同一编号反复重生，代数回绕前的样本也不能再次生效。
			for(auto &Pull : m_aPulls)
				if(Pull.m_Peer == Id)
					Pull.m_Peer = -1;
			for(auto &Peer : m_aPeers)
				if(Peer.m_Id == Id)
					Peer.m_Tick = -1;
		}
	}

	template<typename F>
	bool Confirm(int Tick, F &&Read)
	{
		if(Tick < 0 || Tick <= m_Snapshot || m_LocalId < 0)
			return false;
		m_Snapshot = Tick;
		const int Slot = Tick % CAPACITY;
		if(m_aTicks[Slot] != Tick)
			return false;
		const auto &Entry = m_aHistory[Slot];
		const auto Local = Read(m_LocalId);
		if(!Local)
			return false;
		const int Observed = std::max(Tick, m_Lead.m_Predicted);
		const auto &Pull = m_aPulls[Slot];
		const bool Replayed = Pull.m_Peer >= 0 && m_aPeerGenerations[Pull.m_Peer] == Pull.m_Generation && Local->Difference(Pull.m_Outcome) == 0.f;
		if(!Entry.m_PeerCount && !Replayed)
		{
			m_Correction.Observe(Observed, Local->Difference(Entry.m_Outcome), CORRECTION_DECAY);
			return true;
		}

		float Action = Local->ActionDifference(Entry.m_Outcome);
		float Motion = Local->MotionDifference(Entry.m_Outcome);
		bool Contact = false;
		bool Settled = false;
		if(!Entry.m_PeerCount && Replayed && Pull.m_HookedLocal && Action == 0.f && Motion > 0.f)
		{
			if(const auto Other = Read(Pull.m_Peer))
				Contact = Settled = Other->m_HookedPlayer == m_LocalId;
		}
		for(int i = 0; i < Entry.m_PeerCount && Action < 1.0f; ++i)
		{
			const auto &Peer = m_aPeers[(Entry.m_FirstPeer + i) % PEER_CAPACITY];
			if(Peer.m_Tick != Tick || Peer.m_Generation != m_aPeerGenerations[Peer.m_Id])
				continue;
			if(const auto Actual = Read(static_cast<int>(Peer.m_Id)))
			{
				Contact = true;
				Action = std::max(Action, Actual->m_Freeze.Difference(Peer.m_Freeze));
				const bool Hooked = Actual->m_HookedPlayer == m_LocalId;
				Settled = Replayed && Pull.m_Peer == Peer.m_Id && Pull.m_HookedLocal == Hooked;
				if(Hooked != Peer.m_HookedLocal)
					Motion = 1.0f;
			}
		}
		// 挂错目标、冻解不符及缺少有效关联样本时沿用常规纠偏。网络迟到始终独立计量。
		if(Contact && Motion > 0.0f)
		{
			// 先按上次的跨度结算旧误差。快照离当前预测越远，新反打尚不可见的窗口越长。
			// 双方钩向与本地运动都已被服务器确认时，原分歧中包含真实受力。保留首次偏差，
			// 只在输入有余量时减小它对下一拍的影响。动作分歧和迟到仍使用原有权重。
			if(Settled && Action == 0.f && m_LastTiming >= 0 && static_cast<int64_t>(Observed) - m_LastTiming <= CONFIRMED_TICKS)
			{
				const float Confidence = 1.f - m_ArrivalRisk.At(Observed, ARRIVAL_DECAY);
				Motion *= 1.f - Confidence * (1.f - 0.5f * Motion);
			}
			m_Contact.Observe(Observed, Motion, m_ContactDecay);
			const int Horizon = std::max(1, Observed - Tick);
			m_ContactDecay = std::clamp(1.0f - 0.5f / static_cast<float>(Horizon), CONTACT_DECAY, CORRECTION_DECAY);
		}
		m_Correction.Observe(Observed, Contact ? Action : std::max(Action, Motion), CORRECTION_DECAY);
		return true;
	}

	void ObserveArrival(int Slot, int Tick, int TimeLeftMs)
	{
		if(Slot != m_Slot || Tick <= m_LastTiming)
			return;
		m_LastTiming = Tick;
		// 收到过晚或只剩少量余量时，先收敛不确定的画面外推。网络余量仍由独立的控制器决定。
		const float Risk = std::clamp((4.0f - (float)TimeLeftMs) / 4.0f, 0.0f, 1.0f);
		m_ArrivalRisk.Observe(std::max(Tick, m_Lead.m_Predicted), Risk, ARRIVAL_DECAY);
	}

	// 分歧的上界是 1。下一拍它的权重已不超过到达风险，失去回报后剩下的预警也有明确上限。
	// 只有整个有效期内都不可能改变时钟时，才省去额外的物理世界。实际预览始终正常模拟。
	bool NeedsBranch(int Tick) const
	{
		constexpr int WarningTicks = [] {
			int Steps = 0;
			float Weight = UNCONFIRMED_WEIGHT;
			while(Weight >= MIN_RISK)
			{
				++Steps;
				Weight *= BRANCH_DECAY;
			}
			return Steps;
		}();
		const int LastEvidence = std::min(m_Correction.m_Tick, m_LastTiming);
		if(LastEvidence < 0 || static_cast<int64_t>(Tick) - LastEvidence + WarningTicks - 1 > CONFIRMED_TICKS)
			return true;
		return RiskAt(Tick, 1.0f) > RiskAt(Tick, 0.0f);
	}

	// 已发布的区间不能再改端点。重瞄仍要模拟新的动作，但不会再用到延迟一拍的对照世界。
	bool NeedsPreviewBranch(int Tick) const
	{
		// 临时输入不会进入后续区间，只比较这一拍能达到的两个极值。
		return Tick > m_Lead.m_Predicted && RiskAt(Tick, 1.0f) > RiskAt(Tick, 0.0f);
	}

	// 初次进入、长时间暂停和重复重瞄不重算整段历史。连续追帧则处理之前没显示过的每一拍。
	int FirstProbeTick(int FinalTick) const
	{
		const int Last = m_Lead.m_Predicted;
		return Last >= 0 && Last < FinalTick && static_cast<int64_t>(FinalTick) - Last < CAPACITY ? Last + 1 : FinalTick;
	}

	SAdvance BeginAdvance() const { return {m_Lead, m_Freeze}; }

	void Advance(SAdvance &Pending, int Tick, float Divergence, std::optional<float> FreezeLag = std::nullopt, float Preview = 0.0f, bool Passive = false) const
	{
		auto &Lead = Pending.m_Lead;
		const bool First = Lead.m_Predicted < 0;
		if(Tick < Lead.m_Predicted)
			return;
		const auto Step = [&](int Current, float RiskSample) {
			Lead.m_Divergence.Observe(Current, std::clamp(RiskSample, 0.0f, 1.0f), BRANCH_DECAY);
			// 已显示区间的两个端点固定不动，避免在同一拍内甩钩重演让画面倒退。
			if(Current == Lead.m_Predicted)
				return;
			Lead.m_Start = Lead.m_End;
			Lead.m_Predicted = Current;
			// 未发出的动作只参与当前区间首次选取端点。下一拍按实际输入比较，
			// 不让同拍换钩、改向或跳拍覆盖掉的预览进入常规风险的衰减历史。
			const float Difference = Current == Tick ? std::max(Lead.m_Divergence.m_Value, Preview) : Lead.m_Divergence.m_Value;
			const float Desired = 1.0f - 0.75f * RiskAt(Current, Difference);
			Lead.m_End = std::clamp(Desired, Lead.m_Start - MAX_RETREAT, Lead.m_Start + MAX_RECOVERY);
		};
		// 有些拍已被新快照覆盖，无需补做物理模拟，但提前量仍按实际经过的时间恢复。
		if(Lead.m_Predicted >= 0 && static_cast<int64_t>(Tick) - Lead.m_Predicted < CAPACITY)
			while(static_cast<int64_t>(Tick) - Lead.m_Predicted > 1)
				Step(Lead.m_Predicted + 1, 0.0f);
		Step(Tick, Divergence);
		// 没有真实角色状态的缺拍只恢复风险，不虚构冻解事件。
		Pending.m_Freeze.Publish(Lead, FreezeLag, First, Passive);
	}

	void Publish(int Tick, float Divergence, SAdvance Pending, std::optional<float> FreezeLag = std::nullopt, float Preview = 0.0f, bool Passive = false)
	{
		if(Tick < m_Lead.m_Predicted || Tick < Pending.m_Lead.m_Predicted)
			return;
		Advance(Pending, Tick, Divergence, FreezeLag, Preview, Passive);
		m_Lead = Pending.m_Lead;
		m_Freeze = Pending.m_Freeze;
	}

	void Publish(int Tick, float Divergence) { Publish(Tick, Divergence, BeginAdvance()); }

	// 受冻时无法出钩、移动或跳跃。预测窗口很长时，远端锤醒可能晚于预测的自然脱钩。
	// 保留五拍常规预测，最多回收四拍，剩余冻结拍不足时逐步交还。
	static std::optional<float> RescueLag(float WindowMs, int Remaining)
	{
		const float Ticks = WindowMs * static_cast<float>(SERVER_TICK_SPEED) / 1000.0f;
		if(!(Ticks >= 4.f) || Remaining <= 2)
			return std::nullopt;
		const float Limit = std::min(4.f, (Remaining - 2) * 0.25f);
		return std::clamp(Ticks - 5.f, 0.f, Limit);
	}

	void ObserveRescueInput(int Owner, int Tick, int Predicted, float Intra)
	{
		if(m_Slot < 0 || Owner < 0 || Owner == m_LocalId || Owner >= MAX_CLIENTS || Tick <= m_Snapshot ||
			(m_RescueOwners.contains(Owner) && Tick <= m_aRescueInputs[Owner].m_Tick))
			return;
		const float Age = static_cast<float>(static_cast<int64_t>(Predicted) - Tick - 1) + std::clamp(Intra, 0.f, 1.f);
		m_aRescueInputs[Owner] = {Tick, std::max(0.f, Age)};
		m_RescueOwners.insert(Owner);
	}

	void RetainRescueInputs(const CClientIdSet &Nearby)
	{
		m_RescueOwners &= Nearby;
	}

	std::optional<float> PullLag(int Tick, float WindowMs, int Remaining, const CClientIdSet &Attached) const
	{
		const auto Lag = RescueLag(WindowMs, Remaining);
		if(!Lag || Attached.empty())
			return Lag;
		// 钩住人后，用这条连接实际收到出钩输入时的跨度估计下一次松钩或锤醒的可见时刻。
		// 没收到时保留一段快照间隔，不从冻结前的动作或另一个旁观者推断。
		const float Ticks = WindowMs * static_cast<float>(SERVER_TICK_SPEED) / 1000.f;
		const float Limit = std::min({8.f, Ticks - 1.5f, (Remaining - 2) * 0.25f});
		// 同队玩家勾墙也会广播输入。只看当前正在牵引自己的玩家，互相独立地核对新旧顺序。
		auto Owners = Attached;
		Owners &= m_RescueOwners;
		float Age = -1.f;
		for(int Id : Owners)
		{
			const auto &Input = m_aRescueInputs[Id];
			const int64_t Elapsed = static_cast<int64_t>(Tick) - Input.m_Tick;
			if(Elapsed >= 0 && Elapsed < CAPACITY)
				Age = std::max(Age, Input.m_Age);
		}
		return std::clamp(Age >= 0.f ? Age : Ticks - 2.f, 0.f, Limit);
	}

	struct SFreezeSample
	{
		int m_Remaining;
		int m_Accumulated;

		template<typename TCharacter>
		static SFreezeSample Capture(const TCharacter &Character)
		{
			return {static_cast<int>(std::clamp<int64_t>(Character.m_FreezeTime, 0, std::numeric_limits<int>::max())), Character.m_FreezeAccumulation};
		}

		float Amount(int FutureAlive, int Delay) const
		{
			if(m_Remaining <= 0 || Delay <= 0)
				return 1.0f;
			const int64_t Adjust = std::min<int64_t>(m_Remaining, static_cast<int64_t>(m_Accumulated) - std::max(0, FutureAlive));
			return 1.0f - std::clamp(Adjust / static_cast<float>(Delay), 0.0f, 1.0f);
		}
	};

	// 追帧只保留真实跨过的常规拍。等末拍的解冻外推完成后复用同一条未来轨迹，
	// 不为每个中间结果再复制或推进一份世界，也不在预测中断时改变显示时钟。
	class CReplay
	{
		struct SStep
		{
			int m_Tick;
			float m_Divergence;
			SFreezeSample m_Freeze;
		};
		std::array<SStep, CAPACITY> m_aSteps;
		int m_Count = 0;
		float m_Preview = 0.0f;

	public:
		void RecordPreview(float Divergence) { m_Preview = std::clamp(Divergence, 0.0f, 1.0f); }

		void Record(int Tick, float Divergence, SFreezeSample Freeze)
		{
			// FirstProbeTick 最多回看 CAPACITY - 1 拍，末拍由 Publish 单独处理。
			if(m_Count < CAPACITY)
				m_aSteps[m_Count++] = {Tick, Divergence, Freeze};
		}

		template<typename TLag>
		void Publish(CQpiClock &Clock, int Tick, float Divergence, SFreezeSample Final, int FutureAlive, int Delay, TLag Lag, std::optional<float> RescueLag = std::nullopt, bool Passive = false) const
		{
			const auto Freeze = [&](SFreezeSample Sample, int Age) -> std::optional<float> {
				if(Sample.m_Remaining <= 0)
					return std::nullopt;
				// 自动等待只在没有手动冻结回退时生效，解冻首拍不借用旧的回退深度。
				if(Delay <= 0)
					return RescueLag;
				// 解冻首个可操作拍的存活累计从 2 起步。更早的外推终点还没有这次解冻。
				const int Alive = Age == 0 || FutureAlive > Age + 1 ? FutureAlive - Age : 0;
				return Lag(Sample.Amount(Alive, Delay));
			};
			Passive = Passive && Delay <= 0;
			auto Pending = Clock.BeginAdvance();
			for(int i = 0; i < m_Count; ++i)
			{
				const auto &Step = m_aSteps[i];
				Clock.Advance(Pending, Step.m_Tick, Step.m_Divergence, Freeze(Step.m_Freeze, Tick - Step.m_Tick), 0.f, Passive);
			}
			Clock.Publish(Tick, Divergence, Pending, Freeze(Final, 0), m_Preview, Passive);
		}
	};

	bool WaitingForRescue() const { return m_Freeze.m_Passive; }

	float PresentationOffset(float Intra) const
	{
		if(m_Freeze.m_Tick < 0)
			return Lead(Intra);
		return m_Freeze.m_Start + (m_Freeze.m_End - m_Freeze.m_Start) * std::clamp(Intra, 0.0f, 1.0f);
	}

	float Lead(float Intra) const
	{
		return m_Lead.m_Start + (m_Lead.m_End - m_Lead.m_Start) * std::clamp(Intra, 0.0f, 1.0f);
	}
};

#endif
