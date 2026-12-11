#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_VOTE_OPTION_PACKET_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_VOTE_OPTION_PACKET_H

#include <engine/shared/packer.h>

#include <chrono>
#include <optional>

class CQmVoteOptionBatch
{
	std::optional<std::chrono::nanoseconds> m_LastProgress;

public:
	enum class EStatus
	{
		IDLE,
		RECEIVING,
		INCOMPLETE,
	};

	void Begin(std::chrono::nanoseconds Now) { m_LastProgress = Now; }
	void Reset() { m_LastProgress.reset(); }
	bool IsOpen() const { return m_LastProgress.has_value(); }

	void RecordProgress(std::chrono::nanoseconds Now)
	{
		if(IsOpen())
			m_LastProgress = Now;
	}

	EStatus Status(std::chrono::nanoseconds Now) const
	{
		if(!IsOpen())
			return EStatus::IDLE;
		constexpr auto IDLE_TIMEOUT = std::chrono::seconds(5);
		return Now - *m_LastProgress < IDLE_TIMEOUT ? EStatus::RECEIVING : EStatus::INCOMPLETE;
	}
};

// Reader使用GetString/Error接口；只消费有效前缀，首个解包错误后不再读。
template<typename TReader, typename TConsume>
int ReadQmVoteOptions(TReader &Reader, int NumOptions, TConsume &&Consume)
{
	int Parsed = 0;
	for(; Parsed < NumOptions; ++Parsed)
	{
		const char *pDescription = Reader.GetString(CUnpacker::SANITIZE_CC);
		if(Reader.Error())
			break;
		Consume(Parsed, pDescription);
	}
	return Parsed;
}

#endif
