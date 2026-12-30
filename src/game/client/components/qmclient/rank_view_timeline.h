#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_VIEW_TIMELINE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_VIEW_TIMELINE_H

#include <base/system.h>

#include <engine/shared/protocol.h>
#include <engine/shared/qm_rank_ghost.h>

#include <generated/protocol.h>

#include <game/teamscore.h>

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

namespace qmclient::rank_ghost
{
	inline constexpr int64_t MAX_TIMELINE_BYTES = 128 * 1024 * 1024;

	// 只保存源录像里发生过的回合变化，不改已有时间线缓存的磁盘布局。
	class CViewRoundStarts
	{
		struct SChange
		{
			int m_Tick;
			int m_RoundStart;
		};
		std::vector<SChange> m_vChanges;

	public:
		void Record(int Tick, int RoundStart)
		{
			// 异常录像可能逐帧变更起点。可选的水域记录达到上限后不影响原有回放。
			if(Bytes() >= MAX_TIMELINE_BYTES)
				return;
			if(m_vChanges.empty() || (Tick > m_vChanges.back().m_Tick && RoundStart != m_vChanges.back().m_RoundStart))
				m_vChanges.push_back({Tick, RoundStart});
		}

		int At(int Tick, int Fallback) const
		{
			const auto Next = std::upper_bound(m_vChanges.begin(), m_vChanges.end(), Tick,
				[](int Target, const SChange &Change) { return Target < Change.m_Tick; });
			return Next == m_vChanges.begin() ? Fallback : std::prev(Next)->m_RoundStart;
		}

		size_t Bytes() const { return m_vChanges.size() * sizeof(SChange); }
	};

	struct SViewEvent
	{
		int m_RelTick;
		int m_Type;
		int m_aData[3];
	};
	struct SViewSwitchState
	{
		int m_RelTick;
		int m_HighestSwitchNumber;
		// -1：旧 QMGHEVT2 文件没有记录队伍，回放时沿用查看者当前队伍。
		int m_Team = -1;
		unsigned m_aStatus[8];
	};
	enum class EViewMessageType
	{
		RACE_FINISH,
		RACE_TIME,
		SOUND_GLOBAL,
		MAP_SOUND_GLOBAL,
	};
	struct SViewMessage
	{
		int m_RelTick;
		EViewMessageType m_Type;
		int m_aData[5];
	};
	struct SViewTimeline
	{
		std::vector<SViewEvent> m_vEvents;
		std::vector<SViewSwitchState> m_vSwitchStates;
		std::vector<SViewMessage> m_vMessages;
	};

	// 快进后的事件积压只有落在播放头附近才值得派发：更老的事件位置与当前画面
	// 早已无关，补播只会得到错位的特效与音效。MaxLagTicks 由调用方按 tick 频率给。
	inline bool ViewEventFresh(int EventTick, int CurTick, int MaxLagTicks)
	{
		if(EventTick > CurTick)
			return false;
		return EventTick >= CurTick - std::max(1, MaxLagTicks);
	}

	// 回放开关优先使用录制队伍；旧缓存没有队伍时回落到查看者当前队伍。
	// 渲染和状态写入必须共用这个入口，否则开关会写进一条时间线、画面却读另一条。
	inline int ResolveViewSwitchTeam(int RecordedTeam, int FallbackTeam)
	{
		if(RecordedTeam >= TEAM_FLOCK && RecordedTeam < NUM_DDRACE_TEAMS)
			return RecordedTeam;
		return std::clamp(FallbackTeam, (int)TEAM_FLOCK, (int)NUM_DDRACE_TEAMS - 1);
	}

	static_assert(sizeof(SViewEvent) == sizeof(QmRankViewEvent));
	static_assert(sizeof(SViewSwitchState) == sizeof(QmRankViewSwitchState));
	static_assert(sizeof(SViewMessage) == sizeof(QmRankViewMessage));
	static_assert(sizeof(EViewMessageType) == sizeof(int32_t));

	// 读取 .qmevt：文件字节交给 Rust 校验/解码，这里只负责文件句柄与向现有容器拷贝。
	inline bool ReadViewTimeline(IOHANDLE File, SViewTimeline &Output)
	{
		Output = {};
		if(File == nullptr)
			return false;
		int64_t Remaining = io_length(File) - io_tell(File);
		if(Remaining < 0 || Remaining > MAX_TIMELINE_BYTES)
			return false;
		std::vector<unsigned char> Data;
		try
		{
			Data.resize(static_cast<size_t>(Remaining));
		}
		catch(const std::bad_alloc &)
		{
			return false;
		}
		if(Remaining > 0 && io_read(File, Data.data(), static_cast<unsigned>(Remaining)) != static_cast<unsigned>(Remaining))
			return false;
		void *pHandle = qm_rank_view_timeline_parse(Data.data(), Data.size());
		if(pHandle == nullptr)
			return false;
		struct SHandleGuard
		{
			void *m_pHandle;
			~SHandleGuard() { qm_rank_view_timeline_free(m_pHandle); }
		} Guard{pHandle};
		try
		{
			SViewTimeline Candidate;
			const size_t NumEvents = qm_rank_view_timeline_event_count(pHandle);
			Candidate.m_vEvents.reserve(NumEvents);
			for(size_t Index = 0; Index < NumEvents; ++Index)
			{
				QmRankViewEvent View{};
				if(!qm_rank_view_timeline_event(pHandle, Index, &View))
					return false;
				SViewEvent Event{};
				Event.m_RelTick = View.m_RelTick;
				Event.m_Type = View.m_Type;
				std::copy_n(View.m_aData, 3, Event.m_aData);
				Candidate.m_vEvents.push_back(Event);
			}
			const size_t NumSwitchStates = qm_rank_view_timeline_switch_count(pHandle);
			Candidate.m_vSwitchStates.reserve(NumSwitchStates);
			for(size_t Index = 0; Index < NumSwitchStates; ++Index)
			{
				QmRankViewSwitchState View{};
				if(!qm_rank_view_timeline_switch(pHandle, Index, &View))
					return false;
				SViewSwitchState State{};
				State.m_RelTick = View.m_RelTick;
				State.m_HighestSwitchNumber = View.m_HighestSwitchNumber;
				State.m_Team = View.m_Team;
				std::copy_n(View.m_aStatus, 8, State.m_aStatus);
				Candidate.m_vSwitchStates.push_back(State);
			}
			const size_t NumMessages = qm_rank_view_timeline_message_count(pHandle);
			Candidate.m_vMessages.reserve(NumMessages);
			for(size_t Index = 0; Index < NumMessages; ++Index)
			{
				QmRankViewMessage View{};
				if(!qm_rank_view_timeline_message(pHandle, Index, &View))
					return false;
				SViewMessage Message{};
				Message.m_RelTick = View.m_RelTick;
				Message.m_Type = static_cast<EViewMessageType>(View.m_Type);
				std::copy_n(View.m_aData, 5, Message.m_aData);
				Candidate.m_vMessages.push_back(Message);
			}
			Output = std::move(Candidate);
			return true;
		}
		catch(const std::bad_alloc &)
		{
			return false;
		}
	}

	// 写出 .qmevt：在 Rust 侧完成校验和编码，确认完整成功后再一次性落盘。
	inline bool WriteViewTimeline(IOHANDLE File, const std::vector<SViewEvent> &vEvents, const std::vector<SViewSwitchState> &vSwitchStates, const std::vector<SViewMessage> &vMessages)
	{
		if(File == nullptr)
			return false;
		uint8_t *pData = nullptr;
		size_t DataSize = 0;
		if(!qm_rank_view_timeline_write(
			   reinterpret_cast<const QmRankViewEvent *>(vEvents.data()), vEvents.size(),
			   reinterpret_cast<const QmRankViewSwitchState *>(vSwitchStates.data()), vSwitchStates.size(),
			   reinterpret_cast<const QmRankViewMessage *>(vMessages.data()), vMessages.size(),
			   &pData, &DataSize))
			return false;
		struct SBufferGuard
		{
			uint8_t *m_pData;
			size_t m_Size;
			~SBufferGuard() { qm_rank_view_timeline_free_bytes(m_pData, m_Size); }
		} Guard{pData, DataSize};
		return io_write(File, pData, static_cast<unsigned>(DataSize)) == DataSize;
	}

	inline bool WriteViewTimeline(IOHANDLE File, const SViewTimeline &Timeline)
	{
		return WriteViewTimeline(File, Timeline.m_vEvents, Timeline.m_vSwitchStates, Timeline.m_vMessages);
	}
}

#endif
