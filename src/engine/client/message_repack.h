#ifndef ENGINE_CLIENT_MESSAGE_REPACK_H
#define ENGINE_CLIENT_MESSAGE_REPACK_H

#include "sixup_system_messages.h"

#include <base/log.h>

#include <engine/message.h>
#include <engine/shared/network.h>

#include <generated/protocolglue.h>

namespace client_message
{
	// 普通消息和直接组包的高频输入共用编号转换与头部编码。
	inline bool PackHeader(CPacker &Packer, int Original, bool System, bool NoTranslate, bool Sixup, const CUuidManager &Uuids)
	{
		if(Original < 0)
			return false;
		int MsgId = Original;
		if(Sixup && !NoTranslate)
		{
			if(System)
			{
				MsgId = sixup_translation::OutgoingSystemMessageId(MsgId);
				if(MsgId < 0)
				{
					log_error("net", "0.7 DROP send sys %d", Original);
					return false;
				}
			}
			else
			{
				if(MsgId < OFFSET_UUID)
					MsgId = Msg_SixToSeven(MsgId);
				if(MsgId < 0)
					return false;
			}
		}

		if(Original < OFFSET_UUID)
		{
			if(MsgId >= OFFSET_UUID)
				return false;
			Packer.AddInt((MsgId << 1) | (System ? 1 : 0));
		}
		else
		{
			if(!Uuids.IsValidId(Original))
				return false;
			Packer.AddInt(System ? 1 : 0);
			if(!Uuids.PackUuid(Original, &Packer))
				return false;
		}
		return !Packer.Error();
	}

	inline bool ValidOutput(const CPacker &Packer, int Flags)
	{
		return !Packer.Error() && ((Flags & MSGFLAG_NOSEND) != 0 || Packer.Size() <= NET_MAX_CHUNK_SIZE);
	}

	// 源消息与输出缓冲独立，失败的输出不得进入录像或网络发送。
	inline bool Repack(const CMsgPacker &Msg, CPacker &Packer, bool Sixup, const CUuidManager &Uuids, int Flags)
	{
		Packer.Reset();
		if(Msg.Error() || !PackHeader(Packer, Msg.m_MsgId, Msg.m_System, Msg.m_NoTranslate, Sixup, Uuids))
			return false;
		Packer.AddRaw(Msg.Data(), Msg.Size());
		return ValidOutput(Packer, Flags);
	}
}

#endif
