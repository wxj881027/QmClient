#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_FRIEND_ENTER_NOTIFY_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_FRIEND_ENTER_NOTIFY_H

#include "friend_enter_tracker.h"
#include "friend_greetings.h"

#include <string>

namespace qm_friend_notify
{
	class CEnterNotifier
	{
	public:
		struct CSettings
		{
			bool m_GreetEnabled = false;
			std::string_view m_DefaultText;
			bool m_BroadcastEnabled = false;
			const CFriendGreetings &m_Greetings;

			std::string_view Greeting(std::string_view Name) const
			{
				return m_Greetings.Resolve(Name, m_DefaultText);
			}
		};

	private:
		CEnterTracker m_Tracker;
		CGreetQueue m_Pending;

	public:
		void Reset() noexcept
		{
			m_Tracker.Reset();
			m_Pending.Reset();
		}
		bool HasPending() const { return !m_Pending.Empty(); }
		void CancelPending() noexcept { m_Pending.Reset(); }

		// 只由当前服务端提示推进状态；准备失败保留旧状态，不重新引入名单轮询。
		// Parse 只操作局部跟踪器，完整准备通知与问候后才发布；返回值表示接纳了一次入服。
		template<typename TParse, typename TPrepareBroadcast, typename TShowBroadcast>
		bool OnMessage(const CSettings &Settings, CGreetQueue::CClock::time_point Now, const TParse &Parse, const TPrepareBroadcast &PrepareBroadcast, const TShowBroadcast &ShowBroadcast) noexcept
		{
			if(!Settings.m_GreetEnabled && !Settings.m_BroadcastEnabled)
			{
				Reset();
				return false;
			}
			if(!Settings.m_GreetEnabled)
				m_Pending.Reset();
			try
			{
				CEnterNotifier Candidate = *this;
				const auto Message = Parse(Candidate.m_Tracker);
				if(Message.m_Event == EPresenceEvent::LEAVE)
				{
					Candidate.m_Pending.Remove(Message.m_Name);
					m_Tracker.Swap(Candidate.m_Tracker);
					m_Pending.Swap(Candidate.m_Pending);
					return false;
				}
				if(Message.m_Event != EPresenceEvent::ENTER)
					return false;
				std::string BroadcastText;
				if(Settings.m_BroadcastEnabled)
					BroadcastText = PrepareBroadcast(Message.m_Name);
				if(Settings.m_GreetEnabled && !Settings.Greeting(Message.m_Name).empty())
					Candidate.m_Pending.Add(Message.m_Name, Now);
				m_Tracker.Swap(Candidate.m_Tracker);
				m_Pending.Swap(Candidate.m_Pending);
				if(!BroadcastText.empty())
				{
					try
					{
						ShowBroadcast(BroadcastText);
					}
					catch(...)
					{
						// 显示失败不回退已接纳的消息，也不阻断已经准备好的待发问候。
					}
				}
				return true;
			}
			catch(...)
			{
				return false;
			}
		}

		// 沿原有聊天额度入口重试；发送前准备或回调失败不清空尚未确认的名字。
		template<typename TSend>
		bool TrySend(const CSettings &Settings, CGreetQueue::CClock::time_point Now, const TSend &Send) noexcept
		{
			if(!Settings.m_GreetEnabled)
			{
				m_Pending.Reset();
				return false;
			}
			try
			{
				return m_Pending.TrySend(Now, [&](std::string_view Name) { return Settings.Greeting(Name); }, Send);
			}
			catch(...)
			{
				return false;
			}
		}
	};
}

#endif
