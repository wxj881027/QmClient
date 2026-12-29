#ifndef GAME_CLIENT_PREDICTION_QPI_SAMPLES_H
#define GAME_CLIENT_PREDICTION_QPI_SAMPLES_H

#include "qpi_outcome.h"

#include <engine/shared/protocol.h>

#include <game/client/components/qmclient/input_state.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

// 仅由诊断采样使用。普通预测与提前一拍的预测各自保存首次取景时的结果。
// 二者可能位于不同的渲染帧，服务器只在相同 tick 上各确认一次。
class CQpiSamples
{
public:
	struct SError
	{
		static constexpr float NO_SAMPLE = -2.0f;
		static constexpr float WAITING = -1.0f;
		float m_Distance = NO_SAMPLE;
		int8_t m_HookError = -1;
		int8_t m_FreezeError = -1;

		static SError Compare(const SQpiOutcome &Actual, const SQpiOutcome &Expected)
		{
			SError Result;
			Result.m_Distance = std::hypot(SQpiOutcome::Delta(Actual.m_X, Expected.m_X), SQpiOutcome::Delta(Actual.m_Y, Expected.m_Y));
			Result.m_HookError = Actual.m_HookState != Expected.m_HookState || Actual.m_HookedPlayer != Expected.m_HookedPlayer;
			if(Actual.m_Freeze.m_Known && Expected.m_Freeze.m_Known)
				Result.m_FreezeError = Actual.m_Freeze.Difference(Expected.m_Freeze) != 0.0f;
			return Result;
		}
	};

	struct SResult : SError
	{
		SError m_LastPreview;
		int8_t m_ActionChanged = -1;
	};

private:
	static constexpr int CAPACITY = SERVER_TICK_SPEED * 2;
	struct SEntry
	{
		SQpiOutcome m_Value{};
		uint64_t m_Frame = 0;
		int m_Tick = -1;
	};

	struct SPreview
	{
		SQpiOutcome m_Value{};
		CNetObj_PlayerInput m_FirstInput{};
		uint64_t m_Revision = 0;
		int8_t m_ActionChanged = -1;
	};

	std::array<std::array<SEntry, CAPACITY>, 2> m_aaSamples{};
	std::array<SPreview, CAPACITY> m_aPreviews{};
	int m_Slot = -1;
	int m_Id = -1;
	int m_Confirmed = -1;

	bool CanRecord(int Tick, uint64_t Frame) const
	{
		return m_Id >= 0 && Tick >= 0 && Tick > m_Confirmed && (int64_t)Tick - m_Confirmed < CAPACITY && Frame != 0;
	}

public:
	void Reset()
	{
		if(m_Id < 0)
			return;
		m_Id = -1;
		m_Slot = -1;
		m_Confirmed = -1;
		for(auto &aSamples : m_aaSamples)
			for(auto &Sample : aSamples)
				Sample.m_Tick = -1;
	}

	void Bind(int Slot, int Id, int SnapshotTick)
	{
		if(m_Id == Id && m_Slot == Slot && SnapshotTick >= m_Confirmed && (int64_t)SnapshotTick - m_Confirmed < CAPACITY)
			return;
		Reset();
		m_Slot = Slot;
		m_Id = Id;
		m_Confirmed = SnapshotTick;
	}

	template<typename F>
	bool Record(int Tick, bool Ahead, uint64_t Frame, F &&Read)
	{
		if(!CanRecord(Tick, Frame))
			return false;
		auto &Entry = m_aaSamples[Ahead][Tick % CAPACITY];
		if(Entry.m_Tick >= Tick)
			return false;
		Entry = {Read(), Frame, Tick};
		if(Ahead)
			m_aPreviews[Tick % CAPACITY].m_ActionChanged = -1;
		return true;
	}

	// 记录第一次看到的落点和最后一次实际取景的落点。其间按键发生变化时，保留两份证据。
	// 同一份模拟下的纯插值帧不再读取角色核心。
	template<typename F>
	bool RecordPreview(int Tick, uint64_t Frame, uint64_t Revision, const CNetObj_PlayerInput &Input, F &&Read)
	{
		if(!CanRecord(Tick, Frame))
			return false;
		auto &Preview = m_aPreviews[Tick % CAPACITY];
		const auto &First = m_aaSamples[1][Tick % CAPACITY];
		if(Record(Tick, true, Frame, Read))
		{
			Preview = {First.m_Value, Input, Revision, 0};
			return true;
		}
		if(First.m_Tick == Tick && Preview.m_ActionChanged >= 0 && Preview.m_Revision != Revision)
		{
			Preview.m_Revision = Revision;
			Preview.m_Value = Read();
			if(QmInputActionsChanged(Input, Preview.m_FirstInput))
				Preview.m_ActionChanged = 1;
		}
		return false;
	}

	template<typename F>
	void Confirm(int Slot, int Id, int Tick, const SQpiOutcome &Actual, F &&Store)
	{
		if(m_Slot != Slot || m_Id != Id || Tick < m_Confirmed)
		{
			Bind(Slot, Id, Tick);
			return;
		}
		if(m_Id < 0 || Tick < 0 || Tick <= m_Confirmed)
			return;
		m_Confirmed = Tick;
		for(std::size_t Ahead = 0; Ahead < m_aaSamples.size(); ++Ahead)
		{
			const auto &Entry = m_aaSamples[Ahead][Tick % CAPACITY];
			if(Entry.m_Tick != Tick)
				continue;
			SResult Result{SError::Compare(Actual, Entry.m_Value), {}, -1};
			const auto &Preview = m_aPreviews[Tick % CAPACITY];
			if(Ahead && Preview.m_ActionChanged >= 0)
			{
				Result.m_ActionChanged = Preview.m_ActionChanged;
				Result.m_LastPreview = SError::Compare(Actual, Preview.m_Value);
			}
			Store(Entry.m_Frame, Ahead != 0, Result);
		}
	}
};

#endif
