#include "friend_last_seen.h"

#include <base/system.h>

#include <engine/http.h>
#include <engine/shared/config.h>

#include <game/client/gameclient.h>

#include <new>
#include <stdexcept>

CQmFriendLastSeen::CQmFriendLastSeen() :
	m_Service(HttpGet)
{
}

void CQmFriendLastSeen::OnInit()
{
	(void)m_Service.Load(*Storage(), time_timestamp());
}

const SQmFriendLastSeenEntry *CQmFriendLastSeen::Get(const char *pName)
{
	return g_Config.m_QmFriendLastSeen ? m_Service.Get(pName, time_timestamp()) : nullptr;
}

const SQmFriendLastSeenEntry *CQmFriendLastSeen::GetProfile(const char *pName)
{
	return m_Service.Get(pName, time_timestamp());
}

void CQmFriendLastSeen::OnUpdate()
{
	// 队列只由 Get/GetProfile 决定；始终处理缓存，才能让关闭“显示最近在线”后
	// 仍为可见离线好友和搜索结果补齐皮肤。
	m_Service.Update(*GameClient()->Friends(), *Engine(), *Http(), true, time_timestamp());
}

void CQmFriendLastSeen::OnShutdown()
{
	m_Service.CancelRequests();
	try
	{
		(void)m_Service.Save(*Storage());
	}
	catch(const std::bad_alloc &)
	{
		// 退出边界不重放未知的存储提交，也不让路径转换分配失败阻断关闭。
	}
	catch(const std::length_error &)
	{
	}
}
