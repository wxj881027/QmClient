#ifndef ENGINE_CLIENT_GAME_PING_H
#define ENGINE_CLIENT_GAME_PING_H

#include <engine/shared/uuid_manager.h>

#include <cstdint>

struct SManualPingProbe
{
	// 超时和下次探测按主循环调度。往返耗时则用实际提交和数据报出队时刻。
	int64_t m_StartTime = -1;
	int64_t m_SentAt = -1;

	void Reset()
	{
		m_StartTime = -1;
		m_SentAt = -1;
	}

	bool Begin(int64_t Now)
	{
		if(m_StartTime >= 0)
			return false;

		m_StartTime = Now;
		m_SentAt = Now;
		return true;
	}

	bool HandleTimeout(int64_t Now, int64_t Frequency)
	{
		if(m_StartTime < 0 || Now - m_StartTime < 2 * Frequency)
			return false;
		Reset();
		return true;
	}

	bool HandlePong(int64_t ReceivedAt, int64_t Frequency, float &RttMs)
	{
		if(m_StartTime < 0 || m_SentAt < 0 || ReceivedAt < m_SentAt)
			return false;

		RttMs = (ReceivedAt - m_SentAt) * 1000 / (float)Frequency;
		Reset();
		return true;
	}
};

struct SGamePingProbe
{
	// 超时和下次探测按主循环调度。往返耗时则用实际提交和数据报出队时刻。
	int64_t m_StartTime = -1;
	int64_t m_SentAt = -1;
	int64_t m_NextTime = -1;
	int m_RttMs = -1;
	CUuid m_Uuid = UUID_ZEROED;
	bool m_Legacy = false;

	void Reset()
	{
		m_StartTime = -1;
		m_SentAt = -1;
		m_NextTime = -1;
		m_RttMs = -1;
		m_Uuid = UUID_ZEROED;
		m_Legacy = false;
	}

	void Begin(const CUuid &Uuid, int64_t Now, int64_t Frequency)
	{
		m_StartTime = Now;
		m_SentAt = Now;
		m_NextTime = Now + Frequency;
		m_Uuid = Uuid;
		m_Legacy = false;
	}

	void BeginLegacy(int64_t Now, int64_t Frequency)
	{
		m_StartTime = Now;
		m_SentAt = Now;
		m_NextTime = Now + Frequency;
		m_Uuid = UUID_ZEROED;
		m_Legacy = true;
	}

	bool HandlePong(const CUuid &Uuid, int64_t ReceivedAt, int64_t Frequency, int64_t FrameTime = -1)
	{
		return !m_Legacy && Uuid == m_Uuid && Finish(ReceivedAt, Frequency, FrameTime);
	}

	bool HandleLegacyPong(int64_t ReceivedAt, int64_t Frequency, int64_t FrameTime = -1)
	{
		return m_Legacy && Finish(ReceivedAt, Frequency, FrameTime);
	}

	bool HandleTimeout(int64_t Now, int64_t Frequency)
	{
		if(m_StartTime < 0 || Now - m_StartTime < 2 * Frequency)
			return false;

		Reset();
		m_NextTime = Now + Frequency;
		return true;
	}

private:
	bool Finish(int64_t ReceivedAt, int64_t Frequency, int64_t FrameTime)
	{
		// 主线程拆包前若探测已超时并重发，旧包不能把新的往返时间错误地记成 0。
		if(m_StartTime < 0 || m_SentAt < 0 || ReceivedAt < m_SentAt)
			return false;
		const int RttMs = static_cast<int>((ReceivedAt - m_SentAt) * 1000 / Frequency);
		Reset();
		m_RttMs = RttMs;
		m_NextTime = (FrameTime >= 0 ? FrameTime : ReceivedAt) + Frequency;
		return true;
	}
};

#endif // ENGINE_CLIENT_GAME_PING_H
