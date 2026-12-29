#ifndef ENGINE_CLIENT_INPUT_PACKET_H
#define ENGINE_CLIENT_INPUT_PACKET_H

#include "message_repack.h"

#include <engine/shared/protocolglue.h>

#include <generated/protocol.h>

#include <cstddef>
#include <span>

// 每条连接的协议在这份输入的生命周期内固定。只在序列化时转换 0.7 标志，
// 预测历史始终保留本地枚举。请求完整快照时沿用同一份动作及转换规则。
inline bool PackClientInput(CPacker &Msg, int AckTick, int InputTick, std::span<const int> Input, bool Sixup, const CUuidManager &Uuids)
{
	Msg.Reset();
	if(Input.empty() || Input.size() > MAX_INPUT_SIZE || !client_message::PackHeader(Msg, NETMSG_INPUT, true, false, Sixup, Uuids))
		return false;
	Msg.AddInt(AckTick);
	Msg.AddInt(InputTick);
	Msg.AddInt(static_cast<int>(Input.size_bytes()));
	constexpr size_t FLAGS_OFFSET = offsetof(CNetObj_PlayerInput, m_PlayerFlags) / sizeof(int);
	if(Sixup && Input.size() > FLAGS_OFFSET)
	{
		for(int Word : Input.first(FLAGS_OFFSET))
			Msg.AddInt(Word);
		Msg.AddInt(PlayerFlags_SixToSeven(Input[FLAGS_OFFSET]));
		Input = Input.subspan(FLAGS_OFFSET + 1);
	}
	for(int Word : Input)
		Msg.AddInt(Word);
	return client_message::ValidOutput(Msg, MSGFLAG_FLUSH);
}

#endif
