#include "friend_notify_component.h"

#include <base/log.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/friends.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>

#include <game/client/components/chat.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <string>
#include <string_view>

void CQmFriendNotify::OnConsoleInit()
{
	m_FriendGreetings.Register(*Console());
	ConfigManager()->RegisterCallback([](IConfigManager *pConfig, void *pUser) {
		static_cast<qm_friend_notify::CFriendGreetings *>(pUser)->Save([&](const char *pLine) { pConfig->WriteLine(pLine); });
	},
		&m_FriendGreetings);
}

namespace
{
	// 好友进服默认文案：英文 source key（extract 靠下方 Localize 字面量收录）
	constexpr const char *s_pFriendEnterBroadcastDefaultText = "%s joined this server";
	constexpr const char *s_pFriendEnterGreetDefaultText = "Hi!";

	// 配置为空或仍是出厂默认时走 Localize(字面量)；用户自定义文案再 Localize（无译文则回退原文）
	// 兼容旧版中文默认：映射到英文 source 后再 Localize，避免英文界面锁死中文
	const char *ResolveFriendEnterLocalizeText(const char *pConfigText, const char *pDefaultEnglish)
	{
		if(pConfigText != nullptr)
		{
			if(str_comp(pConfigText, "%s好友进入本服") == 0)
				pConfigText = s_pFriendEnterBroadcastDefaultText;
			else if(str_comp(pConfigText, "你好啊!") == 0)
				pConfigText = s_pFriendEnterGreetDefaultText;
		}

		const bool UseDefault = pConfigText == nullptr || pConfigText[0] == '\0' || str_comp(pConfigText, pDefaultEnglish) == 0;
		if(UseDefault)
		{
			if(pDefaultEnglish == s_pFriendEnterBroadcastDefaultText || str_comp(pDefaultEnglish, s_pFriendEnterBroadcastDefaultText) == 0)
				return Localize("%s joined this server");
			if(pDefaultEnglish == s_pFriendEnterGreetDefaultText || str_comp(pDefaultEnglish, s_pFriendEnterGreetDefaultText) == 0)
				return Localize("Hi!");
			return Localize(pDefaultEnglish);
		}
		return Localize(pConfigText);
	}

	std::string BuildFriendEnterBroadcastText(const char *pTemplate, std::string_view FriendNames)
	{
		const char *pFormat = pTemplate != nullptr && pTemplate[0] != '\0' ? pTemplate : s_pFriendEnterBroadcastDefaultText;
		std::string Result;
		Result.reserve(str_length(pFormat) + FriendNames.size() + 8);

		const std::string_view Placeholder = "%s";
		const std::string_view FormatView = pFormat;
		size_t Pos = 0;
		bool Replaced = false;
		while(true)
		{
			const size_t Match = FormatView.find(Placeholder, Pos);
			if(Match == std::string_view::npos)
			{
				Result.append(FormatView.substr(Pos));
				break;
			}

			Result.append(FormatView.substr(Pos, Match - Pos));
			Result.append(FriendNames);
			Pos = Match + Placeholder.size();
			Replaced = true;
		}

		if(!Replaced)
		{
			// Backward compatibility: if users remove '%s', keep friend names visible.
			Result.clear();
			Result.reserve(FriendNames.size() + FormatView.size());
			Result.append(FriendNames);
			Result.append(FormatView);
		}

		return Result;
	}
}

void CQmFriendNotify::OnUpdate()
{
	CheckFriendOnline();
	CheckFriendEnterGreet();
}

void CQmFriendNotify::OnStateChange(int NewState, int OldState)
{
	if(NewState != IClient::STATE_ONLINE)
	{
		m_FriendOnlineNotifier.Reset();
		m_FriendPruneThrough = 0.0;
		m_FriendOnlineScanner.Reset();
		m_FriendNotifyNextCheck = 0.0;
		ResetFriendEnter();
	}
}

void CQmFriendNotify::CheckFriendOnline()
{
	if(Client()->State() == IClient::STATE_CONNECTING || Client()->State() == IClient::STATE_LOADING)
		return;
	const int Enabled = g_Config.m_QmFriendOnlineNotify;
	if(!Enabled && m_FriendNotifyPrevEnabled == 0)
		return;
	const int IgnoreClanSetting = g_Config.m_ClFriendsIgnoreClan;
	const uint64_t FriendRevision = GameClient()->Friends()->Revision();
	if(m_FriendNotifyPrevEnabled != Enabled || m_FriendNotifyPrevIgnoreClan != IgnoreClanSetting || m_FriendNotifyPrevRevision != FriendRevision)
	{
		m_FriendNotifyPrevEnabled = Enabled;
		m_FriendNotifyPrevIgnoreClan = IgnoreClanSetting;
		m_FriendNotifyPrevRevision = FriendRevision;
		m_FriendNotifyNextCheck = 0.0;
		m_FriendOnlineNotifier.Reset();
		m_FriendPruneThrough = 0.0;
		m_FriendOnlineScanner.Reset();
		m_FriendAutoRefreshNext = 0.0;
	}

	if(!Enabled)
		return;

	IServerBrowser *pServerBrowser = ServerBrowser();
	if(!pServerBrowser)
		return;

	const double Now = LocalTime();
	if(g_Config.m_QmFriendOnlineAutoRefresh != m_FriendAutoRefreshPrevEnabled ||
		g_Config.m_QmFriendOnlineRefreshSeconds != m_FriendAutoRefreshPrevSeconds)
	{
		m_FriendAutoRefreshPrevEnabled = g_Config.m_QmFriendOnlineAutoRefresh;
		m_FriendAutoRefreshPrevSeconds = g_Config.m_QmFriendOnlineRefreshSeconds;
		m_FriendAutoRefreshNext = 0.0;
	}

	const int RefreshInterval = std::max(5, g_Config.m_QmFriendOnlineRefreshSeconds);
	if(Now >= m_FriendAutoRefreshNext && !pServerBrowser->IsGettingServerlist())
	{
		const int CurrentType = pServerBrowser->GetCurrentType();
		// LAN 标签不消费主服务器列表；自动刷新关闭时跳过后台 HTTP 刷新，避免好友扫描在局域网页面触发主服务器请求
		const bool AutoRefresh = g_Config.m_QmFriendOnlineAutoRefresh != 0;
		if(!(CurrentType == IServerBrowser::TYPE_LAN && !AutoRefresh))
		{
			if(AutoRefresh && CurrentType != IServerBrowser::TYPE_LAN)
				pServerBrowser->Refresh(CurrentType, false);
			else
				pServerBrowser->RefreshHttpServerList();
		}
		m_FriendAutoRefreshNext = Now + RefreshInterval;
	}

	// 好友名单变空已随上方版本变化清空。仍保留前面的自动刷新逻辑。
	if(GameClient()->Friends()->NumFriends() <= 0)
		return;

	// 扫描结果发布前不会读取离线记录。保留这段时间观察到的最晚时刻，
	// 即使本地时钟回退，也不让本应到期的旧记录压掉一条新通知。
	m_FriendPruneThrough = std::max(m_FriendPruneThrough, Now);

	if(!m_FriendOnlineScanner.Running() && Now < m_FriendNotifyNextCheck)
		return;
	const bool IgnoreClan = IgnoreClanSetting != 0;
	if(pServerBrowser->IsGettingServerlist() || pServerBrowser->IsServerlistError())
	{
		if(m_FriendOnlineScanner.Running())
			m_FriendOnlineScanner.Reset();
		return;
	}

	const auto *pSnapshot = m_FriendOnlineScanner.Step(*GameClient()->Friends(), *pServerBrowser, IgnoreClan);
	if(pSnapshot == nullptr)
	{
		if(!m_FriendOnlineScanner.Running())
			m_FriendNotifyNextCheck = Now + 1.0;
		return;
	}
	// 仅在同一来源的整轮扫描后提交快照，首次看到某服务器时只建立静默基线。
	m_FriendOnlineNotifier.Prune(m_FriendPruneThrough);
	m_FriendPruneThrough = Now;
	m_FriendOnlineNotifier.Update(pSnapshot->m_vFriends, pSnapshot->m_AvailableServers, Now, [&](const qm_friend_notify::CFriend &Friend) {
		char aBuf[256];
		const char *pMap = Friend.m_Map.empty() ? Localize("Unknown") : Friend.m_Map.c_str();
		str_format(aBuf, sizeof(aBuf), Localize("Your friend %s is online and currently on map %s!"), Friend.m_Name.c_str(), pMap);
		GameClient()->m_Chat.Echo(aBuf);
	});
	m_FriendNotifyNextCheck = Now + 1.0;
}

void CQmFriendNotify::ResetFriendEnter()
{
	m_FriendEnterNotifier.Reset();
}

bool CQmFriendNotify::SyncFriendEnterSettings()
{
	const int EnabledMask = (g_Config.m_QmFriendEnterAutoGreet ? 1 : 0) | (g_Config.m_QmFriendEnterBroadcast ? 2 : 0);
	if(!EnabledMask || Client()->State() != IClient::STATE_ONLINE || GameClient()->Friends()->NumFriends() <= 0)
	{
		if(m_FriendEnterPrevEnabled != 0)
		{
			ResetFriendEnter();
			m_FriendEnterPrevEnabled = 0;
		}
		return false;
	}

	const uint64_t FriendRevision = GameClient()->Friends()->Revision();
	if(m_FriendEnterPrevEnabled != EnabledMask || m_FriendEnterPrevDummy != g_Config.m_ClDummy ||
		m_FriendEnterPrevRevision != FriendRevision)
	{
		m_FriendEnterPrevEnabled = EnabledMask;
		m_FriendEnterPrevDummy = g_Config.m_ClDummy;
		m_FriendEnterPrevRevision = FriendRevision;
		ResetFriendEnter();
	}
	if(!g_Config.m_QmFriendEnterAutoGreet || g_Config.m_QmFriendEnterGreetText[0] == '\0')
		m_FriendEnterNotifier.CancelPending();
	return true;
}

void CQmFriendNotify::CheckFriendEnterGreet()
{
	if(!SyncFriendEnterSettings())
		return;
	const qm_friend_notify::CEnterNotifier::CSettings Settings{g_Config.m_QmFriendEnterAutoGreet != 0,
		ResolveFriendEnterLocalizeText(g_Config.m_QmFriendEnterGreetText, s_pFriendEnterGreetDefaultText), g_Config.m_QmFriendEnterBroadcast != 0, m_FriendGreetings};
	m_FriendEnterNotifier.TrySend(Settings, qm_friend_notify::CGreetQueue::CClock::now(), [&](const std::string &Names) {
		char aMessage[256];
		str_format(aMessage, sizeof(aMessage), "%s: %s", Names.c_str(),
			ResolveFriendEnterLocalizeText(g_Config.m_QmFriendEnterGreetText, s_pFriendEnterGreetDefaultText));
		return GameClient()->m_Chat.SendAutomaticChat(g_Config.m_ClDummy, aMessage);
	});
}

void CQmFriendNotify::HandleFriendEnterMessage(int Sender, int Team, const char *pMessage)
{
	if(Sender != -1 || Team != 0 || pMessage == nullptr || !SyncFriendEnterSettings())
		return;

	const auto LocalName = [&](int Connection) -> const char * {
		if(Connection == IClient::CONN_DUMMY && !Client()->DummyConnected())
			return "";
		const int LocalId = GameClient()->m_aLocalIds[Connection];
		if(LocalId >= 0 && LocalId < MAX_CLIENTS && GameClient()->m_aClients[LocalId].m_Active)
			return GameClient()->m_aClients[LocalId].m_aName;
		return Connection == IClient::CONN_MAIN ? g_Config.m_PlayerName : g_Config.m_ClDummyName;
	};
	const qm_friend_notify::CEnterNotifier::CSettings Settings{g_Config.m_QmFriendEnterAutoGreet != 0,
		ResolveFriendEnterLocalizeText(g_Config.m_QmFriendEnterGreetText, s_pFriendEnterGreetDefaultText), g_Config.m_QmFriendEnterBroadcast != 0, m_FriendGreetings};
	m_FriendEnterNotifier.OnMessage(Settings, qm_friend_notify::CGreetQueue::CClock::now(), [&](qm_friend_notify::CEnterTracker &Tracker) { return Tracker.OnMessage(Sender, Team, pMessage, *GameClient()->Friends(), LocalName(IClient::CONN_MAIN), LocalName(IClient::CONN_DUMMY)); }, [&](const std::string &Name) { return BuildFriendEnterBroadcastText(ResolveFriendEnterLocalizeText(g_Config.m_QmFriendEnterBroadcastText, s_pFriendEnterBroadcastDefaultText), Name); }, [&](const std::string &Text) { GameClient()->m_Broadcast.DoBroadcast(Text.c_str()); });
}
