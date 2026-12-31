#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_REALTIME_INBOX_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_REALTIME_INBOX_H

#include "qm_realtime.h"
#include "qm_realtime_users.h"

#include <engine/engine.h>
#include <engine/shared/jobs.h>
#include <engine/shared/websocket_client.h>

#include <cstdint>
#include <memory>
#include <new>
#include <utility>

// 一条连接只允许一份大消息在途。后续消息仍由有容量限制的传输队列持有，
// 全量、增量和控制消息按接收顺序提交。后台作业不引用连接、客户端或游戏状态。
class CQmRealtimeInbox
{
	static void Decode(const SQmWebSocketMessage &Wire, SQmRealtimeMessage &Message)
	{
		if(Wire.m_Type == EQmWebSocketMessageType::BINARY)
			ParseQmCompressedUsersMessage(Wire.m_Data.data(), Wire.m_Data.size(), Message);
		else
			ParseQmRealtimeMessage(Wire.m_Data.data(), Wire.m_Data.size(), Message);
	}

	class CDecode final : public IJob
	{
		void Run() override
		{
			const auto Wire = std::move(m_Wire);
			Decode(Wire, m_Message);
		}

	public:
		SQmWebSocketMessage m_Wire;
		SQmRealtimeMessage m_Message;
		const int64_t m_Connection;

		CDecode(SQmWebSocketMessage &&Wire, int64_t Connection) :
			m_Wire(std::move(Wire)), m_Connection(Connection)
		{
			Abortable(true);
		}
	};

	std::shared_ptr<CDecode> m_pPending;

	bool Start(IEngine &Engine, SQmWebSocketMessage &Wire, int64_t Connection)
	{
		std::shared_ptr<CDecode> pJob;
		try
		{
			pJob = std::make_shared<CDecode>(std::move(Wire), Connection);
			if(Engine.TryAddJob(pJob))
			{
				m_pPending = std::move(pJob);
				return true;
			}
		}
		catch(const std::bad_alloc &)
		{
		}
		// 入队失败时仍持有原始载荷，不能跳过增量或让下一条消息越过它。
		if(pJob)
			Wire = std::move(pJob->m_Wire);
		return false;
	}

public:
	void Reset()
	{
		if(m_pPending && !m_pPending->Finished())
			m_pPending->Abort();
		m_pPending.reset();
	}

	// 只处理当前连接。重连恰好发生在出队或解码期间时，结果也不能跨连接发布。
	template<typename TStream, typename TConsume>
	bool Pump(IEngine &Engine, TStream &Stream, int64_t Connection, bool AllowCompressed, const TConsume &Consume)
	{
		const auto Current = [&] {
			return Stream.State() == EQmWebSocketState::CONNECTED && Stream.LastConnectedTick() == Connection;
		};
		if(m_pPending && m_pPending->m_Connection != Connection)
			Reset();
		if(!Current())
			return false;
		if(!m_pPending && Stream.PendingMessages() == 0)
			return true;

		constexpr size_t MaxInlineBytes = 4096;
		for(int Count = 0; Count < 8; ++Count)
		{
			if(m_pPending)
			{
				if(!m_pPending->Finished())
					break;
				auto pReady = std::move(m_pPending);
				if(!Current())
					return false;
				if(pReady->State() == IJob::STATE_DONE)
					Consume(pReady->m_Message);
				continue;
			}

			SQmWebSocketMessage Wire;
			if(!Stream.PollMessage(Wire))
				break;
			const bool Compressed = Wire.m_Type == EQmWebSocketMessageType::BINARY;
			if(Compressed && !AllowCompressed)
				continue;
			if((Compressed || Wire.m_Data.size() > MaxInlineBytes) && Start(Engine, Wire, Connection))
				break;
			SQmRealtimeMessage Message;
			Decode(Wire, Message);
			if(!Current())
				return false;
			Consume(Message);
		}
		return Current();
	}
};

#endif
