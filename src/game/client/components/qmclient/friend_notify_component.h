#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_FRIEND_NOTIFY_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_FRIEND_NOTIFY_COMPONENT_H

#include <engine/shared/console.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/friend_enter_notify.h>
#include <game/client/components/qmclient/friend_online_notify.h>
#include <game/client/components/qmclient/friend_online_scan.h>

#include <cstdint>

// 好友上线提醒、服务器列表自动刷新与好友进服问候/播报。
class CQmFriendNotify : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnConsoleInit() override;
	void OnUpdate() override;
	void OnStateChange(int NewState, int OldState) override;

	// 由聊天消息驱动本服好友进服提示；保持原聊天入口调用顺序。
	void HandleFriendEnterMessage(int Sender, int Team, const char *pMessage);
	qm_friend_notify::CFriendGreetings &FriendGreetings() { return m_FriendGreetings; }

private:
	void CheckFriendOnline();
	void ResetFriendEnter();
	bool SyncFriendEnterSettings();
	void CheckFriendEnterGreet();

	qm_friend_notify::COnlineNotifier m_FriendOnlineNotifier;
	double m_FriendPruneThrough = 0.0;
	qm_friend_notify::COnlineScanner m_FriendOnlineScanner;
	double m_FriendNotifyNextCheck = 0.0;
	int m_FriendNotifyPrevEnabled = -1;
	int m_FriendNotifyPrevIgnoreClan = -1;
	uint64_t m_FriendNotifyPrevRevision = 0;
	double m_FriendAutoRefreshNext = 0.0;
	int m_FriendAutoRefreshPrevEnabled = -1;
	int m_FriendAutoRefreshPrevSeconds = -1;
	// 本服进服通知与问候由服务端出入提示驱动，共享事务状态。
	qm_friend_notify::CEnterNotifier m_FriendEnterNotifier;
	int m_FriendEnterPrevEnabled = -1;
	int m_FriendEnterPrevDummy = -1;
	uint64_t m_FriendEnterPrevRevision = 0;
	qm_friend_notify::CFriendGreetings m_FriendGreetings;
};

#endif
