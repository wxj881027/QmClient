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
	RequestUpdate();
}

const SQmFriendLastSeenEntry *CQmFriendLastSeen::Get(const char *pName)
{
	return g_Config.m_QmFriendLastSeen ? GetProfile(pName) : nullptr;
}

const SQmFriendLastSeenEntry *CQmFriendLastSeen::GetProfile(const char *pName)
{
	const auto *pEntry = m_Service.Get(pName, time_timestamp());
	if(m_Service.NeedsUpdate(static_cast<bool>(UpdateSignal())))
		RequestUpdate();
	return pEntry;
}

void CQmFriendLastSeen::OnUpdate()
{
	// 队列只由 Get/GetProfile 决定；始终处理缓存，才能让关闭“显示最近在线”后
	// 仍为可见离线好友和搜索结果补齐皮肤。
	const IFriends &Friends = *GameClient()->Friends();
	m_Service.Update(Friends, *Engine(), *Http(), true, time_timestamp(), UpdateSignal());
	SetUpdateActive(!m_Service.HasRevision(Friends) || m_Service.NeedsUpdate(static_cast<bool>(UpdateSignal())));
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
